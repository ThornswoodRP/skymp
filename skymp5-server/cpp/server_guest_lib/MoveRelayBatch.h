#pragma once
#include "NetworkingInterface.h"
#include "NiPoint3.h"
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <memory>
#include <nlohmann/json_fwd.hpp>
#include <optional>
#include <unordered_set>
#include <vector>

class MpActor;
class PartOne;

namespace MpParallel {
class ThreadPool;
}

// THORNSWOOD (Thornswood #9058). Relays the moves of one packet pump
// together, spread over the CPU's cores once a batch is big enough to pay
// for it. Adapted from the multi-core offload of upstream SkyMP pull request
// 2794 (its ThreadPool is taken as written, parallel/ThreadPool.h).
//
// What stays as it was: every move is taken, validated and applied on the
// main thread in the order it arrived (ActionListener::OnUpdateMovement:
// #1932's teleport fence, #6247's ordering and settled moves, #8935's fall
// set-down), numbered by the server (MpActor::NumberRelayedMove) and never
// sent back to its own sender (#6251). What moves to the workers is only the
// relay fan-out: for each queued move, walk the mover's real listener list,
// ask MoveInterest whether this person gets this move, and send it.
//
// Why only that part: it is the term that grows with the square of a crowd
// (every move goes to everybody who can see the mover) and it only reads the
// world, so it can run while the main thread waits. Everything that writes
// the world, the scripts or the gamemode stays on the main thread, in order.
//
// The batch is open only while ScampServer::Tick pumps the network (Begin
// and End). Moves handled outside a pump, as the tests feed them, are
// relayed at once, the same way. Inside a pump a move is queued, and the
// queue is sent:
//  - before any other packet is handled, so a move still goes out before
//    whatever its sender did next (an animation, a hit, a disconnect);
//  - before a second move of an actor already queued, so one actor's moves
//    go out in order;
//  - at the end of the pump.
//
// A batch sends each person their moves of it together (Thornswood #9117):
// as few sends as PacketBatch.h lets, where each relayed move was a send of
// its own, each one queued under RakNet's locks. The workers first decide
// who is sent what; then, when the send target says Send is thread safe
// (RakNet's queue, the mock server under its lock), each worker sends the
// people of its share, so one person's moves are all sent by one thread, in
// the order they came. Otherwise the calling thread sends them.
//
// Whether a batch runs inline or on the workers is measured, not guessed:
// the cost per relay of each path is kept for each size of batch (a power
// of two of relays), the cheaper one is taken, and one batch in
// kExploreEvery of each size takes the other so a change in load is seen.
// Batches under minRelaysToOffload never wake a worker.
struct MoveRelayConfig
{
  // Off sends every relay at once from OnUpdateMovement, as before #9058.
  bool enabled = true;

  // Threads added to the calling one. 0 picks: the CPU's physical cores
  // less the one Node runs on, at most kMaxAutoWorkers.
  size_t workerThreads = 0;

  // Relays (move times listeners) a batch needs before a worker is woken
  // for it. Measured by unit/MoveRelayBatchBenchmark.cpp: under this the
  // wake costs more than the work it would share.
  size_t minRelaysToOffload = 256;

  static constexpr size_t kMaxAutoWorkers = 8;

  // Reads server-settings.json's optional "moveRelays" object:
  // { "enabled": bool, "workerThreads": n, "minRelaysToOffload": n }.
  static MoveRelayConfig FromServerSettings(const nlohmann::json& settings);

  // workerThreads with 0 resolved.
  size_t ResolveWorkerThreads() const;
};

class MoveRelayBatch
{
public:
  struct Stats
  {
    uint64_t batches = 0;
    uint64_t offloadedBatches = 0;
    uint64_t moves = 0;
    uint64_t relays = 0;          // entries of the movers' listener lists
    uint64_t offloadedRelays = 0; // of those, on the workers
    uint64_t sends = 0;           // sends that carried them (#9117)
    uint64_t inlineNanos = 0;
    uint64_t offloadedNanos = 0;
  };

  explicit MoveRelayBatch(PartOne& partOne);
  ~MoveRelayBatch();

  MoveRelayBatch(const MoveRelayBatch&) = delete;
  MoveRelayBatch& operator=(const MoveRelayBatch&) = delete;

  void Configure(const MoveRelayConfig& config);
  const MoveRelayConfig& GetConfig() const noexcept { return config; }
  size_t GetWorkerCount() const noexcept;

  // The network pump starts and ends. End sends what is queued.
  void Begin();
  void End();

  // Sends what is queued. Called before any packet other than a move.
  void Flush();

  // Relays one move of `actor`, already numbered and serialized. Sent at
  // once outside a pump or when disabled; queued inside one.
  void Relay(MpActor& actor, Networking::UserId senderUserId, bool reliable,
             bool weaponDrawn, const NiPoint3& movedTo, uint32_t relaySeq,
             Networking::PacketData data, size_t length);

  // Counts since the last call.
  Stats TakeStats();

  // For tests: forces every batch of at least minRelaysToOffload relays onto
  // the workers (true) or keeps all inline (false), skipping the measuring.
  void SetForcedPathForTests(std::optional<bool> offload);

private:
  struct Job
  {
    uint32_t formId = 0;
    Networking::UserId senderUserId = Networking::InvalidUserId;
    bool reliable = false;
    bool weaponDrawn = false;
    NiPoint3 movedTo;
    uint32_t relaySeq = 0;
    size_t offset = 0;
    size_t length = 0;
  };

  static constexpr size_t kSizeClasses = 24;
  static constexpr uint32_t kExploreEvery = 16;

  struct PathCost
  {
    double nanosPerRelay = 0;
    bool known = false;
  };

  struct SizeClass
  {
    PathCost inlineCost;
    PathCost offloadCost;
    uint32_t decisions = 0;
  };

  // One move of the batch for one person.
  struct Decided
  {
    uint32_t job = 0;
    Networking::UserId to = Networking::InvalidUserId;
  };

  bool ChooseOffload(size_t relays);
  void Record(size_t relays, bool offloaded, uint64_t nanos);
  // Each return the number of sends made.
  uint64_t FlushInline(const std::vector<MpActor*>& actors);
  uint64_t FlushOffloaded(const std::vector<MpActor*>& actors,
                          const std::vector<size_t>& relaysPerJob,
                          size_t totalRelays);
  // Sends each person in the lists, read in order, their moves (#9117).
  void SendPerPerson(const std::vector<const std::vector<Decided>*>& lists,
                     uint64_t& sends);
  void MaybeLog();

  PartOne& partOne;
  MoveRelayConfig config;
  std::unique_ptr<MpParallel::ThreadPool> pool;

  bool open = false;
  std::vector<Job> jobs;
  std::vector<uint8_t> bytes;
  std::unordered_set<uint32_t> queuedFormIds;

  std::array<SizeClass, kSizeClasses> sizeClasses{};
  std::optional<bool> forcedPath;
  bool lastBatchOffloaded = false;

  Stats stats;
  Stats minuteStats;
  std::chrono::steady_clock::time_point minuteStart;
};
