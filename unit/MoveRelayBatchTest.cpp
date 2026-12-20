// Thornswood #9058: the moves of one network pump relayed together, spread
// over the cores once a batch is big enough (MoveRelayBatch.h). These check
// that the batch sends exactly what relaying each move at once sends.
#include "MoveRelayBatch.h"
#include "TestUtils.hpp"
#include <catch2/catch_all.hpp>

#include "MessageSerializerFactory.h"
#include "MsgType.h"
#include "UpdateMovementMessage.h"
#include <algorithm>
#include <map>
#include <mutex>

namespace {

struct RelayBatchSent
{
  Networking::UserId to = Networking::InvalidUserId;
  std::vector<uint8_t> bytes;
  bool reliable = false;
  bool operator<(const RelayBatchSent& rhs) const
  {
    return std::tie(to, bytes, reliable) <
      std::tie(rhs.to, rhs.bytes, rhs.reliable);
  }
  bool operator==(const RelayBatchSent& rhs) const
  {
    return to == rhs.to && bytes == rhs.bytes && reliable == rhs.reliable;
  }
};

// Records every send. Says Send is thread safe or not as asked, so both of
// the batch's ways of sending are checked.
class RelayBatchRecorder : public Networking::ISendTarget
{
public:
  explicit RelayBatchRecorder(bool threadSafe_)
    : threadSafe(threadSafe_)
  {
  }

  void Send(Networking::UserId to, Networking::PacketData data, size_t length,
            bool reliable) override
  {
    std::lock_guard<std::mutex> lock(mutex);
    sent.push_back({ to, std::vector<uint8_t>(data, data + length),
                     reliable });
  }

  bool IsSendThreadSafe() const override { return threadSafe; }

  std::vector<RelayBatchSent> sent;

private:
  const bool threadSafe;
  std::mutex mutex;
};

constexpr uint32_t kRelayBatchFirstForm = 0xff010000;

// `people` people in one cell, `spacing` units apart on a line, each the
// listener of every other one.
void RelayBatchCrowd(PartOne& partOne, int people, float spacing)
{
  for (int i = 0; i < people; ++i) {
    DoConnect(partOne, i);
    const uint32_t formId = kRelayBatchFirstForm + i;
    partOne.CreateActor(formId, { spacing * i, 0.f, 0.f }, 0.f, 0x3c);
    GiveStoredAppearance(partOne.worldState.GetFormAt<MpActor>(formId));
    partOne.SetUserActor(i, formId);
  }
}

nlohmann::json RelayBatchMove(PartOne& partOne, int person, uint32_t seq,
                              bool settled, bool weaponDrawn, float spacing)
{
  auto& actor =
    partOne.worldState.GetFormAt<MpActor>(kRelayBatchFirstForm + person);
  auto j = jMovement;
  j["idx"] = actor.GetIdx();
  j["data"]["pos"] = { spacing * person + static_cast<float>(seq % 7),
                       static_cast<float>(seq % 5), 0.f };
  j["data"]["moveSeq"] = seq;
  j["data"]["isWeapDrawn"] = weaponDrawn;
  if (settled) {
    j["data"]["settled"] = true;
  }
  return j;
}

// Plays the same moves into a PartOne whose batch is set as given, in
// pumps of `perPump` moves, and returns what was sent.
std::vector<RelayBatchSent> RelayBatchPlay(std::optional<bool> offload,
                                           bool threadSafe, int people,
                                           float spacing, int pumps,
                                           int perPump)
{
  RelayBatchRecorder recorder(threadSafe);
  PartOne partOne(&recorder);
  RelayBatchCrowd(partOne, people, spacing);

  // The batch reads each listener's drawn weapon and place when it is sent,
  // at the end of the pump, where relaying at once read them when the move
  // came. Both are right; for the two to send the same, a listener's weapon
  // stays as it is through the play (every fifth person's drawn).
  for (int i = 0; i < people; ++i) {
    partOne.worldState.GetFormAt<MpActor>(kRelayBatchFirstForm + i)
      .SetAnimationVariableBool(
        AnimationVariableBool::kVariable__skymp_isWeapDrawn, i % 5 == 0);
  }

  if (offload.has_value()) {
    MoveRelayConfig config;
    config.workerThreads = 3;
    config.minRelaysToOffload = 1;
    partOne.GetMoveRelays().Configure(config);
    partOne.GetMoveRelays().SetForcedPathForTests(offload);
  }

  recorder.sent.clear();
  std::vector<uint32_t> seq(people, 0);
  uint32_t step = 0;
  for (int p = 0; p < pumps; ++p) {
    partOne.GetMoveRelays().Begin();
    for (int m = 0; m < perPump; ++m) {
      // A spread of senders, some twice in one pump, every eighth move
      // settled.
      const int person = static_cast<int>((step * 7 + p) % people);
      ++step;
      DoMessage(partOne, person,
                RelayBatchMove(partOne, person, ++seq[person], step % 8 == 0,
                               person % 5 == 0, spacing));
    }
    partOne.GetMoveRelays().End();
  }
  return recorder.sent;
}

size_t RelayBatchMoves(const std::vector<RelayBatchSent>& sent)
{
  auto serializer = MessageSerializerFactory::CreateMessageSerializer();
  size_t n = 0;
  for (auto& s : sent) {
    auto result = serializer->Deserialize(s.bytes.data(), s.bytes.size());
    if (result && result->msgType == MsgType::UpdateMovement) {
      ++n;
    }
  }
  return n;
}

// What each person was sent, in the order they were sent it. Which person
// is sent to first is not kept: the batch walks each mover's listener list
// when it sends, and the list's order can change within a pump (a listener
// that moves is taken out and put back), while each person's own
// connection sees the same moves in the same order.
std::map<Networking::UserId, std::vector<RelayBatchSent>> RelayBatchPerPerson(
  const std::vector<RelayBatchSent>& sent)
{
  std::map<Networking::UserId, std::vector<RelayBatchSent>> perPerson;
  for (auto& s : sent) {
    perPerson[s.to].push_back(s);
  }
  return perPerson;
}

std::vector<RelayBatchSent> RelayBatchSorted(std::vector<RelayBatchSent> v)
{
  std::sort(v.begin(), v.end());
  return v;
}

}

TEST_CASE("A batch on the workers sends each person what relaying each "
          "move at once sends them, in the same order, when only the "
          "decisions are spread",
          "[MoveRelayBatch]")
{
  // 3000 units apart along a line: most pairs are past the full-rate
  // radius, so interest management is in play too.
  for (float spacing : { 50.f, 3000.f }) {
    const auto atOnce = RelayBatchPerPerson(
      RelayBatchPlay(std::nullopt, false, 24, spacing, 12, 40));
    REQUIRE(atOnce.size() == 24);
    REQUIRE(RelayBatchPerPerson(RelayBatchPlay(true, false, 24, spacing, 12,
                                               40)) == atOnce);
    REQUIRE(RelayBatchPerPerson(RelayBatchPlay(false, false, 24, spacing, 12,
                                               40)) == atOnce);
  }
}

TEST_CASE("A batch that sends from the workers sends the same relays, and "
          "keeps each mover's moves in order for each person",
          "[MoveRelayBatch]")
{
  const auto atOnce = RelayBatchPlay(std::nullopt, true, 24, 3000.f, 12, 40);
  const auto spread = RelayBatchPlay(true, true, 24, 3000.f, 12, 40);
  REQUIRE(RelayBatchSorted(spread) == RelayBatchSorted(atOnce));

  // Same person, same mover: the relayed numbers only go up.
  std::map<std::pair<Networking::UserId, uint32_t>, uint32_t> last;
  auto serializer = MessageSerializerFactory::CreateMessageSerializer();
  for (auto& s : spread) {
    auto result = serializer->Deserialize(s.bytes.data(), s.bytes.size());
    REQUIRE(result);
    REQUIRE(result->msgType == MsgType::UpdateMovement);
    auto& msg =
      *reinterpret_cast<UpdateMovementMessage*>(result->message.get());
    auto& prev = last[{ s.to, msg.idx }];
    REQUIRE(*msg.data.moveSeq > prev);
    prev = *msg.data.moveSeq;
  }
}

TEST_CASE("Queued moves go out before the next packet that is not a move",
          "[MoveRelayBatch]")
{
  RelayBatchRecorder recorder(false);
  PartOne partOne(&recorder);
  RelayBatchCrowd(partOne, 3, 50.f);

  MoveRelayConfig config;
  config.workerThreads = 1;
  partOne.GetMoveRelays().Configure(config);

  recorder.sent.clear();
  partOne.GetMoveRelays().Begin();
  DoMessage(partOne, 0, RelayBatchMove(partOne, 0, 1, false, false, 50.f));
  REQUIRE(RelayBatchMoves(recorder.sent) == 0); // queued

  // Another packet: the move goes first.
  DoMessage(partOne, 1,
            nlohmann::json{ { "t", MsgType::CustomPacket },
                            { "contentJsonDump", "{}" } });
  REQUIRE(RelayBatchMoves(recorder.sent) == 2);

  // Somebody leaves: queued moves go before.
  DoMessage(partOne, 0, RelayBatchMove(partOne, 0, 2, false, false, 50.f));
  REQUIRE(RelayBatchMoves(recorder.sent) == 2);
  DoDisconnect(partOne, 2);
  REQUIRE(RelayBatchMoves(recorder.sent) == 4);

  // The same mover twice in one pump: the first goes before the second is
  // queued. The one who left is sent nothing.
  DoMessage(partOne, 0, RelayBatchMove(partOne, 0, 3, false, false, 50.f));
  REQUIRE(RelayBatchMoves(recorder.sent) == 4);
  DoMessage(partOne, 0, RelayBatchMove(partOne, 0, 4, false, false, 50.f));
  REQUIRE(RelayBatchMoves(recorder.sent) == 5);
  partOne.GetMoveRelays().End();
  REQUIRE(RelayBatchMoves(recorder.sent) == 6);
}

TEST_CASE("A mover gone before its batch is sent is relayed to nobody",
          "[MoveRelayBatch]")
{
  RelayBatchRecorder recorder(false);
  PartOne partOne(&recorder);
  RelayBatchCrowd(partOne, 3, 50.f);
  MoveRelayConfig config;
  config.workerThreads = 1;
  partOne.GetMoveRelays().Configure(config);

  recorder.sent.clear();
  partOne.GetMoveRelays().Begin();
  DoMessage(partOne, 0, RelayBatchMove(partOne, 0, 1, false, false, 50.f));
  partOne.worldState.DestroyForm(kRelayBatchFirstForm);
  recorder.sent.clear();
  partOne.GetMoveRelays().End();
  REQUIRE(RelayBatchMoves(recorder.sent) == 0);
}

TEST_CASE("Batches under the offload floor never reach a worker",
          "[MoveRelayBatch]")
{
  RelayBatchRecorder recorder(true);
  PartOne partOne(&recorder);
  RelayBatchCrowd(partOne, 6, 50.f);

  MoveRelayConfig config;
  config.workerThreads = 2;
  config.minRelaysToOffload = 1000;
  partOne.GetMoveRelays().Configure(config);
  partOne.GetMoveRelays().TakeStats();

  uint32_t seq = 0;
  for (int p = 0; p < 20; ++p) {
    partOne.GetMoveRelays().Begin();
    for (int person = 0; person < 6; ++person) {
      DoMessage(partOne, person,
                RelayBatchMove(partOne, person, ++seq, false, false, 50.f));
    }
    partOne.GetMoveRelays().End();
  }
  const auto stats = partOne.GetMoveRelays().TakeStats();
  REQUIRE(stats.batches == 20);
  REQUIRE(stats.moves == 120);
  REQUIRE(stats.relays == 120 * 6); // each one's list holds itself too
  REQUIRE(stats.offloadedBatches == 0);
}

TEST_CASE("Big batches are weighed both ways and both are measured",
          "[MoveRelayBatch]")
{
  RelayBatchRecorder recorder(true);
  PartOne partOne(&recorder);
  RelayBatchCrowd(partOne, 40, 50.f);

  MoveRelayConfig config;
  config.workerThreads = 2;
  config.minRelaysToOffload = 64;
  partOne.GetMoveRelays().Configure(config);
  partOne.GetMoveRelays().TakeStats();

  uint32_t seq = 0;
  for (int p = 0; p < 64; ++p) {
    partOne.GetMoveRelays().Begin();
    for (int person = 0; person < 40; ++person) {
      DoMessage(partOne, person,
                RelayBatchMove(partOne, person, ++seq, false, false, 50.f));
    }
    partOne.GetMoveRelays().End();
  }
  const auto stats = partOne.GetMoveRelays().TakeStats();
  REQUIRE(stats.batches == 64);
  // The first of a size is tried on the workers, the second inline, and
  // one in sixteen after takes the path that measured worse.
  REQUIRE(stats.offloadedBatches >= 1);
  REQUIRE(stats.offloadedBatches < stats.batches);
}

TEST_CASE("moveRelays in server-settings.json", "[MoveRelayBatch]")
{
  auto config = MoveRelayConfig::FromServerSettings(nlohmann::json::object());
  REQUIRE(config.enabled);
  REQUIRE(config.workerThreads == 0);
  REQUIRE(config.ResolveWorkerThreads() <= MoveRelayConfig::kMaxAutoWorkers);

  config = MoveRelayConfig::FromServerSettings(nlohmann::json{
    { "moveRelays",
      { { "enabled", false },
        { "workerThreads", 5 },
        { "minRelaysToOffload", 900 } } } });
  REQUIRE_FALSE(config.enabled);
  REQUIRE(config.ResolveWorkerThreads() == 5);
  REQUIRE(config.minRelaysToOffload == 900);

  REQUIRE_THROWS(MoveRelayConfig::FromServerSettings(
    nlohmann::json{ { "moveRelays", { { "workerThreads", -1 } } } }));
  REQUIRE_THROWS(MoveRelayConfig::FromServerSettings(
    nlohmann::json{ { "moveRelays", { { "enabled", 1 } } } }));
}
