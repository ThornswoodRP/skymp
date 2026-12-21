// Thornswood #9058: a synthetic crowd, to measure the move relay batch
// (MoveRelayBatch.h) against relaying each move at once. Hidden from the
// normal run; run it with
//
//   ./unit/unit "[MoveRelayBench]"
//
// Every person stands in one cell inside a circle, everybody the listener
// of everybody. Moves arrive the way this fork's clients send them: one per
// person every 130 ms while they move (#6247), every eighth the settled one.
// The server's loop ticks every few milliseconds, so a pump carries only the
// moves that came since the last one; three loads are measured:
//  - "5 ms": a pump after a 5 ms tick (Dev's loop runs about 5.3 ms late at
//    p50, 6 to 12 Dec 2026),
//  - "80 ms": a pump after the loop was held 80 ms (Dev's worst minute),
//  - "every": every person's move in every pump, upstream's own benchmark.
// Each pump is timed from the first packet handled to the last relay sent,
// through PartOne::HandlePacket as ScampServer::Tick pumps it, binary moves
// as clients send them.
//
// The sends go to a started RakNet peer, to people it does not know: the
// cost of RakPeer::Send queueing each one (its lock, its copy) is the real
// one, and RakNet's own thread then drops them.
#include "MoveRelayBatch.h"
#include "PacketBatch.h"
#include "TestUtils.hpp"
#include <catch2/catch_all.hpp>

#include "MessageSerializerFactory.h"
#include "MsgType.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <slikenet/BitStream.h>
#include <slikenet/peerinterface.h>
#include <string>
#include <thread>

namespace {

// Counts sends without the counting itself being what is measured: one
// atomic shared by four threads made a send-nothing target five times
// slower on the workers than inline (cache line traffic, the same thing
// upstream's 61e190ed found in its own test targets).
class CrowdBenchCounter
{
public:
  void Add(uint64_t n = 1)
  {
    const size_t slot =
      std::hash<std::thread::id>{}(std::this_thread::get_id()) % kSlots;
    counts[slot].n.fetch_add(n, std::memory_order_relaxed);
  }
  uint64_t Load() const
  {
    uint64_t total = 0;
    for (auto& c : counts) {
      total += c.n.load(std::memory_order_relaxed);
    }
    return total;
  }

private:
  static constexpr size_t kSlots = 64;
  struct alignas(64) Slot
  {
    std::atomic<uint64_t> n{ 0 };
  };
  std::array<Slot, kSlots> counts;
};

// The messages in one send: a PacketBatch's (Thornswood #9117), or one.
uint64_t CrowdBenchMessages(Networking::PacketData data, size_t length)
{
  uint64_t n = 0;
  if (!PacketBatch::ForEach(data, length,
                            [&](const uint8_t*, size_t) { ++n; })) {
    n = 1;
  }
  return n;
}

class CrowdBenchRakNet : public Networking::ISendTarget
{
public:
  CrowdBenchRakNet()
  {
    peer = SLNet::RakPeerInterface::GetInstance();
    SLNet::SocketDescriptor socket(0, "127.0.0.1");
    if (peer->Startup(1, &socket, 1) != SLNet::RAKNET_STARTED) {
      throw std::runtime_error("RakNet did not start");
    }
  }

  ~CrowdBenchRakNet() override
  {
    peer->Shutdown(0);
    SLNet::RakPeerInterface::DestroyInstance(peer);
  }

  void Send(Networking::UserId to, Networking::PacketData data, size_t length,
            bool reliable) override
  {
    peer->Send(reinterpret_cast<const char*>(data), static_cast<int>(length),
               MEDIUM_PRIORITY, reliable ? RELIABLE_ORDERED : UNRELIABLE, 0,
               SLNet::RakNetGUID(1000000 + to), false);
    sends.Add();
    relays.Add(CrowdBenchMessages(data, length));
  }

  bool IsSendThreadSafe() const override { return true; }

  CrowdBenchCounter sends;
  CrowdBenchCounter relays;

private:
  SLNet::RakPeerInterface* peer = nullptr;
};

// Sends nothing: what the relay costs without the transport.
class CrowdBenchNull : public Networking::ISendTarget
{
public:
  void Send(Networking::UserId, Networking::PacketData data, size_t length,
            bool) override
  {
    sends.Add();
    relays.Add(CrowdBenchMessages(data, length));
  }
  bool IsSendThreadSafe() const override { return true; }
  CrowdBenchCounter sends;
  CrowdBenchCounter relays;
};

enum class CrowdBenchMode
{
  AtOnce,   // no batch: each move relayed as it is handled (skymp #382)
  Measured, // the batch as it ships: inline or workers, as measured
  Workers,  // every batch over the floor on the workers
};

struct CrowdBenchResult
{
  double microsPerPump = 0;
  double relaysPerPump = 0; // moves relayed, each counted once
  double sendsPerPump = 0;  // sends they went in
  double offloadedShare = 0;
};

constexpr uint32_t kCrowdBenchFirstForm = 0xff020000;

template <class Target = CrowdBenchRakNet>
CrowdBenchResult CrowdBenchRun(int people, float radius, double movesPerPump,
                               CrowdBenchMode mode, size_t workers, int pumps)
{
  Target target;
  PartOne partOne(&target);

  std::mt19937 rng(9058);
  std::uniform_real_distribution<float> unit(0.f, 1.f);
  std::vector<NiPoint3> home(people);
  for (int i = 0; i < people; ++i) {
    const float r = radius * std::sqrt(unit(rng));
    const float a = 6.2831853f * unit(rng);
    home[i] = { r * std::cos(a), r * std::sin(a), 0.f };
    DoConnect(partOne, i);
    const uint32_t formId = kCrowdBenchFirstForm + i;
    partOne.CreateActor(formId, home[i], 0.f, 0x3c);
    GiveStoredAppearance(partOne.worldState.GetFormAt<MpActor>(formId));
    partOne.SetUserActor(i, formId);
  }

  if (mode != CrowdBenchMode::AtOnce) {
    MoveRelayConfig config;
    config.workerThreads = workers;
    partOne.GetMoveRelays().Configure(config);
    if (mode == CrowdBenchMode::Workers) {
      partOne.GetMoveRelays().SetForcedPathForTests(true);
    }
  }

  // Every pump's packets, made before anything is timed.
  auto serializer = MessageSerializerFactory::CreateMessageSerializer();
  std::vector<std::vector<std::pair<int, std::vector<uint8_t>>>> plan(pumps);
  std::vector<uint32_t> seq(people, 0);
  double carry = 0;
  int next = 0;
  for (int p = 0; p < pumps; ++p) {
    carry += movesPerPump;
    while (carry >= 1.0) {
      carry -= 1.0;
      const int person = next;
      next = (next + 1) % people;
      const uint32_t s = ++seq[person];
      auto j = jMovement;
      j["idx"] =
        partOne.worldState.GetFormAt<MpActor>(kCrowdBenchFirstForm + person)
          .GetIdx();
      j["data"]["pos"] = { home[person].x + static_cast<float>(s % 9),
                           home[person].y + static_cast<float>(s % 4), 0.f };
      j["data"]["runMode"] = "Walking";
      j["data"]["moveSeq"] = s;
      if (s % 8 == 0) {
        j["data"]["settled"] = true;
      }
      SLNet::BitStream stream;
      serializer->Serialize(j.dump().c_str(), stream);
      const auto bytes = stream.GetData();
      plan[p].emplace_back(
        person,
        std::vector<uint8_t>(bytes, bytes + stream.GetNumberOfBytesUsed()));
    }
  }

  const int warmup = pumps / 10;
  std::chrono::nanoseconds timed{ 0 };
  uint64_t sendsBefore = 0;
  uint64_t relaysBefore = 0;
  partOne.GetMoveRelays().TakeStats();
  for (int p = 0; p < pumps; ++p) {
    if (p == warmup) {
      sendsBefore = target.sends.Load();
      relaysBefore = target.relays.Load();
      partOne.GetMoveRelays().TakeStats();
    }
    const auto start = std::chrono::steady_clock::now();
    partOne.GetMoveRelays().Begin();
    for (auto& [person, bytes] : plan[p]) {
      PartOne::HandlePacket(&partOne, person, Networking::PacketType::Message,
                            bytes.data(), bytes.size());
    }
    partOne.GetMoveRelays().End();
    const auto took = std::chrono::steady_clock::now() - start;
    if (p >= warmup) {
      timed += took;
    }
  }

  const auto stats = partOne.GetMoveRelays().TakeStats();
  const int counted = pumps - warmup;
  CrowdBenchResult r;
  r.microsPerPump = timed.count() / 1000.0 / counted;
  r.relaysPerPump =
    static_cast<double>(target.relays.Load() - relaysBefore) / counted;
  r.sendsPerPump =
    static_cast<double>(target.sends.Load() - sendsBefore) / counted;
  r.offloadedShare = stats.batches
    ? static_cast<double>(stats.offloadedBatches) / stats.batches
    : 0.0;
  return r;
}

}

TEST_CASE("Move relay batch against a synthetic crowd", "[MoveRelayBench][.]")
{
  // A shared machine's timings wander by a third from one run to the next,
  // so each load is run five times, the three ways in turn, and the median
  // of each way is printed.
  constexpr int kRounds = 5;
  const size_t workers = MoveRelayConfig{}.ResolveWorkerThreads();
  std::printf("move relay batch, %zu worker threads besides the caller, "
              "median of %d rounds\n",
              workers, kRounds);
  std::printf("%6s %7s %6s %8s %10s %10s %10s %10s %8s %9s\n", "people",
              "radius", "load", "moves", "relays", "batched", "at once",
              "measured", "workers", "measured");
  std::printf("%6s %7s %6s %8s %10s %10s %10s %10s %8s %9s\n", "", "", "",
              "a pump", "sent", "sends", "us", "us", "us", "offload");

  struct Load
  {
    const char* name;
    double millis; // 0: every person in every pump
  };
  const auto median = [](std::vector<double> v) {
    std::sort(v.begin(), v.end());
    return v[v.size() / 2];
  };
  for (int people : { 50, 110, 200, 400 }) {
    for (float radius : { 1500.f, 6000.f }) {
      for (Load load :
           { Load{ "5 ms", 5 }, Load{ "80 ms", 80 }, Load{ "every", 0 } }) {
        const double moves =
          load.millis ? people * load.millis / 130.0 : people;
        const int pumps = std::max(100, static_cast<int>(20000 / moves));
        const CrowdBenchMode order[3] = { CrowdBenchMode::AtOnce,
                                          CrowdBenchMode::Measured,
                                          CrowdBenchMode::Workers };
        std::vector<double> micros[3];
        std::vector<double> offloaded;
        double relays = 0;
        double batchedSends = 0;
        for (int round = 0; round < kRounds; ++round) {
          for (int k = 0; k < 3; ++k) {
            const int m = (round + k) % 3;
            const auto r =
              CrowdBenchRun(people, radius, moves, order[m], workers, pumps);
            micros[m].push_back(r.microsPerPump);
            if (order[m] == CrowdBenchMode::AtOnce) {
              relays = r.relaysPerPump;
            } else {
              // The same relays go out whichever way they are sent, but
              // for the few pairs a band edge apart: the batch reads where
              // a listener is at the end of the pump, not when the move
              // came.
              REQUIRE(std::abs(r.relaysPerPump - relays) <
                      0.001 * relays + 0.5);
            }
            if (order[m] == CrowdBenchMode::Measured) {
              offloaded.push_back(r.offloadedShare);
              batchedSends = r.sendsPerPump;
            }
          }
        }
        std::printf(
          "%6d %7.0f %6s %8.1f %10.0f %10.0f %10.1f %10.1f %8.1f %8.0f%%\n",
          people, radius, load.name, moves, relays, batchedSends,
          median(micros[0]), median(micros[1]), median(micros[2]),
          median(offloaded) * 100);
        std::fflush(stdout);
      }
    }
  }
}

// One load, picked by the environment, for a profiler:
// CROWD_PEOPLE, CROWD_RADIUS, CROWD_MS (0: every person every pump),
// CROWD_MODE (atonce, measured, workers), CROWD_TARGET (raknet, null),
// CROWD_PUMPS.
TEST_CASE("Move relay batch, one load from the environment",
          "[MoveRelayBenchOne][.]")
{
  auto env = [](const char* name, const char* fallback) {
    const char* v = std::getenv(name);
    return std::string(v ? v : fallback);
  };
  const int people = std::stoi(env("CROWD_PEOPLE", "110"));
  const float radius = std::stof(env("CROWD_RADIUS", "1500"));
  const double millis = std::stod(env("CROWD_MS", "80"));
  const std::string modeName = env("CROWD_MODE", "atonce");
  const std::string targetName = env("CROWD_TARGET", "raknet");
  const int pumps = std::stoi(env("CROWD_PUMPS", "200"));
  const auto mode = modeName == "workers" ? CrowdBenchMode::Workers
    : modeName == "measured"              ? CrowdBenchMode::Measured
                                          : CrowdBenchMode::AtOnce;
  const double moves = millis ? people * millis / 130.0 : people;
  const size_t workers = MoveRelayConfig{}.ResolveWorkerThreads();
  const auto r = targetName == "null"
    ? CrowdBenchRun<CrowdBenchNull>(people, radius, moves, mode, workers,
                                    pumps)
    : CrowdBenchRun<CrowdBenchRakNet>(people, radius, moves, mode, workers,
                                      pumps);
  std::printf("%d people, radius %.0f, %.1f moves a pump, %s, %s: %.1f us a "
              "pump, %.0f relays in %.0f sends, %.0f%% offloaded\n",
              people, radius, moves, modeName.c_str(), targetName.c_str(),
              r.microsPerPump, r.relaysPerPump, r.sendsPerPump,
              r.offloadedShare * 100);
}
