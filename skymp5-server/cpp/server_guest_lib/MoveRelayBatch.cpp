#include "MoveRelayBatch.h"
#include "MoveInterest.h"
#include "MpActor.h"
#include "PacketBatch.h"
#include "PartOne.h"
#include "parallel/CoreCount.h"
#include "parallel/ThreadPool.h"
#include <algorithm>
#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>
#include <stdexcept>
#include <unordered_map>

namespace {

// The one copy of the relay decision, run by both paths: to whom of the
// mover's listeners this move goes. Reads the world only.
template <class Emit>
void FanOut(PartOne& partOne, MpActor& actor, Networking::UserId senderUserId,
            bool reliable, bool weaponDrawn, const NiPoint3& movedTo,
            uint32_t relaySeq, Emit&& emit)
{
  const uint32_t moverFormId = actor.GetFormId();

  // Never back to the game that sent it (Thornswood #6251): it knows where
  // its own character and its own NPCs are, and every move it sent came back
  // to it once.
  for (MpActor* listener : actor.GetActorListeners()) {
    const Networking::UserId targetUserId =
      partOne.serverState.UserByActor(listener);
    if (targetUserId == Networking::InvalidUserId ||
        targetUserId == senderUserId) {
      continue;
    }
    // Thornswood #9058: a person far from the mover is sent fewer of its
    // moves (MoveInterest says how many and which). Never the settled one.
    if (!reliable) {
      const bool armed = weaponDrawn ||
        listener->GetAnimationVariableBool(
          AnimationVariableBool::kVariable__skymp_isWeapDrawn);
      const uint32_t skip = MoveInterest::SkipFactor(
        (listener->GetPos() - movedTo).SqrLength(), armed);
      if (!MoveInterest::Transmits(skip, moverFormId, targetUserId,
                                   relaySeq)) {
        continue;
      }
    }
    emit(targetUserId);
  }
}

size_t SizeClassOf(size_t relays, size_t classes)
{
  size_t c = 0;
  while (relays > 1 && c + 1 < classes) {
    relays >>= 1;
    ++c;
  }
  return c;
}

// Relays one worker task takes at least: below this a task costs more to
// hand out than to run.
constexpr size_t kMinRelaysPerTask = 64;

template <typename T>
T ReadNumber(const nlohmann::json& obj, const char* key, T fallback)
{
  auto it = obj.find(key);
  if (it == obj.end() || it->is_null()) {
    return fallback;
  }
  if (!it->is_number_integer() || it->get<int64_t>() < 0) {
    throw std::runtime_error(std::string("moveRelays.") + key +
                             " must be a number, 0 or more");
  }
  return it->get<T>();
}
}

MoveRelayConfig MoveRelayConfig::FromServerSettings(
  const nlohmann::json& settings)
{
  MoveRelayConfig config;
  auto it = settings.find("moveRelays");
  if (it == settings.end() || it->is_null()) {
    return config;
  }
  if (!it->is_object()) {
    throw std::runtime_error("moveRelays must be an object");
  }
  const auto& obj = *it;
  if (auto enabled = obj.find("enabled"); enabled != obj.end()) {
    if (!enabled->is_boolean()) {
      throw std::runtime_error("moveRelays.enabled must be true or false");
    }
    config.enabled = enabled->get<bool>();
  }
  config.workerThreads =
    ReadNumber<size_t>(obj, "workerThreads", config.workerThreads);
  config.minRelaysToOffload =
    ReadNumber<size_t>(obj, "minRelaysToOffload", config.minRelaysToOffload);
  return config;
}

size_t MoveRelayConfig::ResolveWorkerThreads() const
{
  if (workerThreads != 0) {
    return workerThreads;
  }
  // One core is Node's, which runs the tick and takes slot 0 of every batch.
  const size_t physical = MpParallel::PhysicalCoreCount();
  return std::min(physical > 1 ? physical - 1 : 0, kMaxAutoWorkers);
}

MoveRelayBatch::MoveRelayBatch(PartOne& partOne_)
  : partOne(partOne_)
  , minuteStart(std::chrono::steady_clock::now())
{
  // Constructed off: a PartOne made by a test relays at once and starts no
  // thread until Configure asks for them.
  config.enabled = false;
}

MoveRelayBatch::~MoveRelayBatch() = default;

void MoveRelayBatch::Configure(const MoveRelayConfig& newConfig)
{
  Flush();
  config = newConfig;
  pool.reset();
  sizeClasses = {};
  lastBatchOffloaded = false;
  if (config.enabled) {
    pool =
      std::make_unique<MpParallel::ThreadPool>(config.ResolveWorkerThreads());
  }
}

size_t MoveRelayBatch::GetWorkerCount() const noexcept
{
  return pool ? pool->GetWorkerCount() : 0;
}

void MoveRelayBatch::Begin()
{
  open = config.enabled;
}

void MoveRelayBatch::End()
{
  // Closed first: if a send throws, what is left still goes at once.
  open = false;
  Flush();
  MaybeLog();
}

void MoveRelayBatch::Relay(MpActor& actor, Networking::UserId senderUserId,
                           bool reliable, bool weaponDrawn,
                           const NiPoint3& movedTo, uint32_t relaySeq,
                           Networking::PacketData data, size_t length)
{
  if (!open) {
    auto& sendTarget = partOne.GetSendTarget();
    FanOut(partOne, actor, senderUserId, reliable, weaponDrawn, movedTo,
           relaySeq, [&](Networking::UserId targetUserId) {
             sendTarget.Send(targetUserId, data, length, reliable);
           });
    return;
  }

  const uint32_t formId = actor.GetFormId();
  if (queuedFormIds.count(formId)) {
    // One actor's moves go out in the order they came.
    Flush();
  }

  if (jobs.empty() && lastBatchOffloaded && pool) {
    // The last batch went to the workers, so this one likely will: wake
    // them now, while the rest of the pump is read, rather than when it is
    // handed over (ThreadPool::Prime).
    pool->Prime(pool->GetSlotCount());
  }

  Job job;
  job.formId = formId;
  job.senderUserId = senderUserId;
  job.reliable = reliable;
  job.weaponDrawn = weaponDrawn;
  job.movedTo = movedTo;
  job.relaySeq = relaySeq;
  job.offset = bytes.size();
  job.length = length;
  bytes.insert(bytes.end(), data, data + length);
  jobs.push_back(job);
  queuedFormIds.insert(formId);
}

void MoveRelayBatch::Flush()
{
  if (jobs.empty()) {
    return;
  }

  struct Clear
  {
    MoveRelayBatch& self;
    ~Clear()
    {
      self.jobs.clear();
      self.bytes.clear();
      self.queuedFormIds.clear();
    }
  } clear{ *this };

  // An actor queued earlier in the pump may be gone by now (a script
  // destroyed it, its owner left): its move goes to nobody.
  std::vector<MpActor*> actors(jobs.size(), nullptr);
  std::vector<size_t> relaysPerJob(jobs.size(), 0);
  size_t totalRelays = 0;
  for (size_t i = 0; i < jobs.size(); ++i) {
    const auto& form = partOne.worldState.LookupFormByIdNoLoad(jobs[i].formId);
    actors[i] = form ? form->AsActor() : nullptr;
    if (actors[i]) {
      relaysPerJob[i] = actors[i]->GetActorListeners().size();
      totalRelays += relaysPerJob[i];
    }
  }

  const bool offload = ChooseOffload(totalRelays);
  const auto start = std::chrono::steady_clock::now();
  const uint64_t sends = offload
    ? FlushOffloaded(actors, relaysPerJob, totalRelays)
    : FlushInline(actors);
  const auto nanos =
    static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(
                            std::chrono::steady_clock::now() - start)
                            .count());

  Record(totalRelays, offload, nanos);
  lastBatchOffloaded = offload;

  for (Stats* s : { &stats, &minuteStats }) {
    ++s->batches;
    s->moves += jobs.size();
    s->relays += totalRelays;
    s->sends += sends;
    if (offload) {
      ++s->offloadedBatches;
      s->offloadedRelays += totalRelays;
      s->offloadedNanos += nanos;
    } else {
      s->inlineNanos += nanos;
    }
  }
}

void MoveRelayBatch::SendPerPerson(
  const std::vector<const std::vector<Decided>*>& lists, uint64_t& sends)
{
  // Thornswood #9117: each person's moves of the batch, in the order they
  // came, sent as few times as PacketBatch lets: the moves that may be lost
  // apart from the settled ones, which must arrive, so each goes with the
  // reliability it had alone. One mover is queued once in a batch, so this
  // reorders nothing one mover sent.
  struct Person
  {
    Networking::UserId to = Networking::InvalidUserId;
    std::vector<uint32_t> unreliable;
    std::vector<uint32_t> reliable;
  };
  std::unordered_map<Networking::UserId, size_t> slotOf;
  std::vector<Person> people;
  for (const auto* list : lists) {
    for (const Decided& d : *list) {
      auto [it, inserted] = slotOf.try_emplace(d.to, people.size());
      if (inserted) {
        people.push_back(Person{ d.to, {}, {} });
      }
      Person& person = people[it->second];
      (jobs[d.job].reliable ? person.reliable : person.unreliable)
        .push_back(d.job);
    }
  }

  auto& sendTarget = partOne.GetSendTarget();
  PacketBatch::Writer writer;
  for (const Person& person : people) {
    for (const bool reliable : { false, true }) {
      const auto send = [&](const uint8_t* data, size_t length) {
        sendTarget.Send(person.to, data, length, reliable);
        ++sends;
      };
      for (const uint32_t j : reliable ? person.reliable : person.unreliable) {
        writer.Add(bytes.data() + jobs[j].offset, jobs[j].length, send);
      }
      writer.Finish(send);
    }
  }
}

uint64_t MoveRelayBatch::FlushInline(const std::vector<MpActor*>& actors)
{
  std::vector<Decided> decided;
  for (size_t i = 0; i < jobs.size(); ++i) {
    if (!actors[i]) {
      continue;
    }
    const Job& job = jobs[i];
    FanOut(
      partOne, *actors[i], job.senderUserId, job.reliable, job.weaponDrawn,
      job.movedTo, job.relaySeq, [&](Networking::UserId targetUserId) {
        decided.push_back(Decided{ static_cast<uint32_t>(i), targetUserId });
      });
  }
  uint64_t sends = 0;
  SendPerPerson({ &decided }, sends);
  return sends;
}

uint64_t MoveRelayBatch::FlushOffloaded(
  const std::vector<MpActor*>& actors, const std::vector<size_t>& relaysPerJob,
  size_t totalRelays)
{
  const bool sendOnWorkers = partOne.GetSendTarget().IsSendThreadSafe();

  // Contiguous runs of moves of about equal relays, twice as many as there
  // are threads so a slow run does not hold the rest.
  const size_t wanted = std::max<size_t>(
    1, std::min(pool->GetSlotCount() * 2, totalRelays / kMinRelaysPerTask));
  const size_t perTask = (totalRelays + wanted - 1) / wanted;

  std::vector<std::pair<size_t, size_t>> ranges;
  size_t begin = 0;
  size_t acc = 0;
  for (size_t i = 0; i < jobs.size(); ++i) {
    acc += relaysPerJob[i];
    if (acc >= perTask) {
      ranges.emplace_back(begin, i + 1);
      begin = i + 1;
      acc = 0;
    }
  }
  if (begin < jobs.size()) {
    ranges.emplace_back(begin, jobs.size());
  }

  // First the workers decide, each for its run of moves, who is sent what.
  // Each decision goes to the share of its person (Thornswood #9117): one
  // person's moves are all in one share, so one thread puts them in as few
  // sends as they fit. Where the send target is not thread safe there is
  // one share, sent here.
  const size_t shares = sendOnWorkers ? ranges.size() : 1;
  std::vector<std::vector<std::vector<Decided>>> decided(
    ranges.size(), std::vector<std::vector<Decided>>(shares));
  std::vector<std::exception_ptr> errors(ranges.size());

  std::vector<MpParallel::ThreadPool::Task> tasks;
  tasks.reserve(ranges.size());
  for (size_t t = 0; t < ranges.size(); ++t) {
    tasks.emplace_back([&, t](size_t) {
      try {
        for (size_t i = ranges[t].first; i < ranges[t].second; ++i) {
          if (!actors[i]) {
            continue;
          }
          const Job& job = jobs[i];
          FanOut(partOne, *actors[i], job.senderUserId, job.reliable,
                 job.weaponDrawn, job.movedTo, job.relaySeq,
                 [&](Networking::UserId targetUserId) {
                   decided[t][targetUserId % shares].push_back(
                     Decided{ static_cast<uint32_t>(i), targetUserId });
                 });
        }
      } catch (...) {
        errors[t] = std::current_exception();
      }
    });
  }
  pool->Run(tasks);

  // As one thread would: the first failure stops the pump's handling of
  // this batch and reaches whoever handles the pump's errors.
  for (auto& error : errors) {
    if (error) {
      std::rethrow_exception(error);
    }
  }

  // Then each share is sent, runs in order, so a person gets the moves in
  // the order they came.
  std::vector<uint64_t> sends(shares, 0);
  std::vector<std::exception_ptr> sendErrors(shares);
  const auto sendShare = [&](size_t k) {
    try {
      std::vector<const std::vector<Decided>*> lists;
      lists.reserve(ranges.size());
      for (size_t t = 0; t < ranges.size(); ++t) {
        lists.push_back(&decided[t][k]);
      }
      SendPerPerson(lists, sends[k]);
    } catch (...) {
      sendErrors[k] = std::current_exception();
    }
  };
  if (sendOnWorkers) {
    std::vector<MpParallel::ThreadPool::Task> sendTasks;
    sendTasks.reserve(shares);
    for (size_t k = 0; k < shares; ++k) {
      sendTasks.emplace_back([&, k](size_t) { sendShare(k); });
    }
    pool->Run(sendTasks);
  } else {
    sendShare(0);
  }
  for (auto& error : sendErrors) {
    if (error) {
      std::rethrow_exception(error);
    }
  }

  uint64_t total = 0;
  for (uint64_t n : sends) {
    total += n;
  }
  return total;
}

bool MoveRelayBatch::ChooseOffload(size_t relays)
{
  if (!pool || pool->GetWorkerCount() == 0 ||
      relays < config.minRelaysToOffload) {
    return false;
  }
  if (forcedPath) {
    return *forcedPath;
  }
  SizeClass& c = sizeClasses[SizeClassOf(relays, kSizeClasses)];
  ++c.decisions;
  if (!c.offloadCost.known) {
    return true;
  }
  if (!c.inlineCost.known) {
    return false;
  }
  const bool offloadIsCheaper =
    c.offloadCost.nanosPerRelay < c.inlineCost.nanosPerRelay;
  if (c.decisions % kExploreEvery == 0) {
    return !offloadIsCheaper;
  }
  return offloadIsCheaper;
}

void MoveRelayBatch::Record(size_t relays, bool offloaded, uint64_t nanos)
{
  if (relays < config.minRelaysToOffload || relays == 0 || forcedPath) {
    return;
  }
  SizeClass& c = sizeClasses[SizeClassOf(relays, kSizeClasses)];
  PathCost& cost = offloaded ? c.offloadCost : c.inlineCost;
  const double sample =
    static_cast<double>(nanos) / static_cast<double>(relays);
  constexpr double kWeight = 0.25;
  cost.nanosPerRelay = cost.known
    ? cost.nanosPerRelay + kWeight * (sample - cost.nanosPerRelay)
    : sample;
  cost.known = true;
}

void MoveRelayBatch::SetForcedPathForTests(std::optional<bool> offload)
{
  forcedPath = offload;
}

MoveRelayBatch::Stats MoveRelayBatch::TakeStats()
{
  Stats taken = stats;
  stats = {};
  return taken;
}

// TEMPORARY Thornswood #10723: read next by the work on the server in crowds
void MoveRelayBatch::MaybeLog()
{
  const auto now = std::chrono::steady_clock::now();
  if (now - minuteStart < std::chrono::minutes(1)) {
    return;
  }
  const Stats s = minuteStats;
  minuteStats = {};
  minuteStart = now;
  if (s.relays < config.minRelaysToOffload) {
    // A quiet minute: nothing was big enough to weigh.
    return;
  }
  const auto perRelay = [](uint64_t nanos, uint64_t relays) {
    return relays ? static_cast<double>(nanos) / relays : 0.0;
  };
  spdlog::info("move relays: {} batches, {} on {} workers; {} moves, {} "
               "relays, {} on the workers; {} sends; {:.0f} ns a relay "
               "inline, {:.0f} on the workers",
               s.batches, s.offloadedBatches, GetWorkerCount(), s.moves,
               s.relays, s.offloadedRelays, s.sends,
               perRelay(s.inlineNanos, s.relays - s.offloadedRelays),
               perRelay(s.offloadedNanos, s.offloadedRelays));
}
// END TEMPORARY Thornswood #10723
