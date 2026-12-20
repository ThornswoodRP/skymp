#include "MoveRelayBatch.h"
#include "MoveInterest.h"
#include "MpActor.h"
#include "PartOne.h"
#include "parallel/CoreCount.h"
#include "parallel/ThreadPool.h"
#include <algorithm>
#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>
#include <stdexcept>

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
    pool = std::make_unique<MpParallel::ThreadPool>(
      config.ResolveWorkerThreads());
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
  if (offload) {
    FlushOffloaded(actors, relaysPerJob, totalRelays);
  } else {
    FlushInline(actors);
  }
  const auto nanos = static_cast<uint64_t>(
    std::chrono::duration_cast<std::chrono::nanoseconds>(
      std::chrono::steady_clock::now() - start)
      .count());

  Record(totalRelays, offload, nanos);
  lastBatchOffloaded = offload;

  for (Stats* s : { &stats, &minuteStats }) {
    ++s->batches;
    s->moves += jobs.size();
    s->relays += totalRelays;
    if (offload) {
      ++s->offloadedBatches;
      s->offloadedRelays += totalRelays;
      s->offloadedNanos += nanos;
    } else {
      s->inlineNanos += nanos;
    }
  }
}

void MoveRelayBatch::FlushInline(const std::vector<MpActor*>& actors)
{
  auto& sendTarget = partOne.GetSendTarget();
  for (size_t i = 0; i < jobs.size(); ++i) {
    if (!actors[i]) {
      continue;
    }
    const Job& job = jobs[i];
    const auto data = bytes.data() + job.offset;
    FanOut(partOne, *actors[i], job.senderUserId, job.reliable,
           job.weaponDrawn, job.movedTo, job.relaySeq,
           [&](Networking::UserId targetUserId) {
             sendTarget.Send(targetUserId, data, job.length, job.reliable);
           });
  }
}

void MoveRelayBatch::FlushOffloaded(const std::vector<MpActor*>& actors,
                                    const std::vector<size_t>& relaysPerJob,
                                    size_t totalRelays)
{
  auto& sendTarget = partOne.GetSendTarget();
  const bool sendOnWorkers = sendTarget.IsSendThreadSafe();

  // Contiguous runs of moves of about equal relays, twice as many as there
  // are threads so a slow run does not hold the rest.
  const size_t wanted = std::max<size_t>(
    1,
    std::min(pool->GetSlotCount() * 2, totalRelays / kMinRelaysPerTask));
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

  // When the target is not thread safe the workers only decide; each run's
  // list of (move, person) is then sent here, runs in order, so moves go
  // out in the order they came.
  std::vector<std::vector<std::pair<size_t, Networking::UserId>>> decided(
    sendOnWorkers ? 0 : ranges.size());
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
          const auto data = bytes.data() + job.offset;
          if (sendOnWorkers) {
            FanOut(partOne, *actors[i], job.senderUserId, job.reliable,
                   job.weaponDrawn, job.movedTo, job.relaySeq,
                   [&](Networking::UserId targetUserId) {
                     sendTarget.Send(targetUserId, data, job.length,
                                     job.reliable);
                   });
          } else {
            auto& out = decided[t];
            FanOut(partOne, *actors[i], job.senderUserId, job.reliable,
                   job.weaponDrawn, job.movedTo, job.relaySeq,
                   [&](Networking::UserId targetUserId) {
                     out.emplace_back(i, targetUserId);
                   });
          }
        }
      } catch (...) {
        errors[t] = std::current_exception();
      }
    });
  }

  pool->Run(tasks);

  for (size_t t = 0; t < decided.size(); ++t) {
    if (errors[t]) {
      break;
    }
    for (auto [i, targetUserId] : decided[t]) {
      const Job& job = jobs[i];
      sendTarget.Send(targetUserId, bytes.data() + job.offset, job.length,
                      job.reliable);
    }
  }

  // As one thread would: the first failure stops the pump's handling of
  // this batch and reaches whoever handles the pump's errors.
  for (auto& error : errors) {
    if (error) {
      std::rethrow_exception(error);
    }
  }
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
               "relays, {} on the workers; {:.0f} ns a relay inline, {:.0f} "
               "on the workers",
               s.batches, s.offloadedBatches, GetWorkerCount(), s.moves,
               s.relays, s.offloadedRelays,
               perRelay(s.inlineNanos, s.relays - s.offloadedRelays),
               perRelay(s.offloadedNanos, s.offloadedRelays));
}
