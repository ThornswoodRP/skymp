#include "ActionListener.h"
#include "ChangeValuesMessage.h"
#include "FallReports.h"
#include "MessageSerializerFactory.h"
#include "TestUtils.hpp"
#include "UpdateAnimationMessage.h"
#include "gamemode_events/DyingEvent.h"
#include <algorithm>
#include <catch2/catch_all.hpp>
#include <chrono>
#include <cmath>
#include <limits>
#include <slikenet/BitStream.h>
#include <vector>

PartOne& GetPartOne();

namespace {
constexpr uint32_t player = 0xff000000;

struct FallListener : FakeListener
{
  explicit FallListener(WorldState& world_)
    : world(world_)
  {
  }

  bool OnMpApiEvent(const GameModeEvent& event) override
  {
    const std::string name = event.GetName();
    if (name == "onFallDamage") {
      const auto args = nlohmann::json::parse(event.GetArgumentsJsonArray());
      REQUIRE(args.size() == 2);
      REQUIRE(args.at(0) == player);
      losses.push_back(args.at(1).get<double>());
    }
    if (name == "onDying") {
      fallsBeforeDying = losses.size();
      if (keepAlive) {
        auto* dying = dynamic_cast<DyingEvent*>(
          world.currentGameModeEventsStack.back());
        REQUIRE(dying != nullptr);
        dying->SetKeptHealthPercentage(0.05f);
        return false;
      }
    }
    return true;
  }

  WorldState& world;
  std::vector<double> losses;
  size_t fallsBeforeDying = 0;
  bool keepAlive = false;
};

struct FallFixture
{
  PartOne& p = GetPartOne();
  std::shared_ptr<FallListener> listener =
    std::make_shared<FallListener>(p.worldState);
  MpActor* actor = nullptr;

  FallFixture()
  {
    p.AddListener(listener);
    DoConnect(p, 0);
    p.CreateActor(player, { 0, 0, 0 }, 0, 0x3c);
    p.SetUserActor(0, player);
    actor = &p.worldState.GetFormAt<MpActor>(player);
    actor->SetPercentages({ 1.f, 1.f, 1.f });
    p.Messages().clear();
  }

  ~FallFixture()
  {
    p.DestroyActor(player);
    DoDisconnect(p, 0);
    auto& ls = p.worldState.listeners;
    ls.erase(std::remove(ls.begin(), ls.end(), listener), ls.end());
  }

  void Send(nlohmann::json message)
  {
    SLNet::BitStream packet;
    auto serializer = MessageSerializerFactory::CreateMessageSerializer();
    serializer->Serialize(message.dump().c_str(), packet);
    REQUIRE(packet.GetNumberOfBytesUsed() > 1);
    REQUIRE(packet.GetData()[1] == message.at("t").get<int>());
    PartOne::HandlePacket(&p, 0, Networking::PacketType::Message,
                          packet.GetData(), packet.GetNumberOfBytesUsed());
  }

  void Land(uint32_t seq, float before = 100.f, float maximum = 100.f,
            uint32_t teleport = 0)
  {
    Send({ { "t", MsgType::FallLanding }, { "idx", actor->GetIdx() },
           { "seq", seq }, { "teleportSeq", teleport }, { "before", before },
           { "maximum", maximum } });
  }

  void After(uint32_t seq, float after, uint32_t teleport = 0)
  {
    Send({ { "t", MsgType::FallHealth }, { "idx", actor->GetIdx() },
           { "seq", seq }, { "teleportSeq", teleport }, { "after", after } });
  }

  float Health() const { return actor->GetActorValues().healthPercentage; }

  void Jump()
  {
    uint8_t relayed[] = { Networking::MinPacketId, '{', '}' };
    RawMessageData raw{};
    raw.userId = 0;
    raw.unparsed = relayed;
    raw.unparsedLength = std::size(relayed);
    UpdateAnimationMessage msg;
    msg.idx = actor->GetIdx();
    msg.data.animEventName = "JumpLand";
    msg.data.numChanges = 1;
    p.GetActionListener().OnUpdateAnimation(raw, msg);
  }

  void Follow(uint32_t seq, float health)
  {
    Send({ { "t", MsgType::AfterFallValues }, { "idx", actor->GetIdx() },
           { "seq", seq }, { "data", { { "health", health } } } });
  }

  void ServerHealth(float health)
  {
    actor->NetSetPercentages(
      { health, 1.f, 1.f }, nullptr,
      std::vector<espm::ActorValue>{ espm::ActorValue::Health });
  }

  void RequireCorrection(float health)
  {
    REQUIRE(p.Messages().size() == 1);
    const auto& reply = p.Messages().front();
    REQUIRE(reply.reliable);
    REQUIRE(reply.j.at("t") == MsgType::ChangeValues);
    REQUIRE(reply.j.at("idx") == actor->GetIdx());
    const auto& values = reply.j.at("data");
    REQUIRE(values.size() == 1);
    REQUIRE(std::abs(values.at("health").get<float>() - health) < .000001f);
  }

  void ChangeHealth(float health)
  {
    RawMessageData raw{};
    raw.userId = 0;
    ChangeValuesMessage msg;
    msg.data.health = health;
    p.GetActionListener().OnChangeValues(raw, msg);
  }
};
}

TEST_CASE_METHOD(FallFixture, "One fall uses its own maximum in either order",
                 "[FallDamage]")
{
  SECTION("49 percent")
  {
    Land(1, 200, 200);
    REQUIRE(listener->losses.empty());
    After(1, 102);
    REQUIRE(listener->losses == std::vector<double>{ 0.49 });
    REQUIRE(Health() == 0.51f);
  }
  SECTION("Exactly half from below full health, health packet first")
  {
    actor->SetPercentages({ .9f, 1.f, 1.f });
    After(2, 40);
    REQUIRE(Health() == .9f);
    REQUIRE(listener->losses.empty());
    Land(2, 90);
    REQUIRE(listener->losses == std::vector<double>{ 0.50 });
    REQUIRE(Health() == 0.4f);
  }
  SECTION("Two quarter falls stay separate")
  {
    Land(3);
    After(3, 75);
    After(4, 50);
    Land(4, 75);
    REQUIRE(listener->losses == std::vector<double>{ 0.25, 0.25 });
    REQUIRE(Health() == 0.5f);
  }
}

TEST_CASE_METHOD(FallFixture, "Only native fall damage is attributed to a fall",
                 "[FallDamage]")
{
  Jump();
  SECTION("Ordinary jump")
  {
    Land(1);
    After(1, 100);
    REQUIRE(Health() == 1.f);
    REQUIRE(listener->losses.empty());
  }
  SECTION("A spell or hit lands with the player")
  {
    Land(1);
    ChangeHealth(.4f);
    REQUIRE(Health() == .4f);
    REQUIRE(listener->losses.empty());
    After(1, 100);
    REQUIRE(listener->losses.empty());
    REQUIRE(Health() == .4f);
  }
  SECTION("Damage before the native call is excluded")
  {
    Land(1, 40);
    After(1, 25);
    REQUIRE(listener->losses == std::vector<double>{ 0.15 });
    REQUIRE(Health() == .25f);
  }
  SECTION("Another loss between packets cannot be spent twice")
  {
    After(1, 25);
    ChangeHealth(.5f);
    Land(1);
    REQUIRE(listener->losses == std::vector<double>{ 0.25 });
    REQUIRE(Health() == .25f);
  }
  SECTION("An unrelated server health change is never a fall")
  {
    actor->NetSetPercentages(
      { .2f, 1.f, 1.f }, nullptr,
      std::vector<espm::ActorValue>{ espm::ActorValue::Health });
    REQUIRE(Health() == .2f);
    REQUIRE(listener->losses.empty());
  }
}

TEST_CASE_METHOD(FallFixture, "An independent server hit crossing a landing",
                 "[FallDamage]")
{
  SECTION("A spell taking ten points cannot hide an exact half")
  {
    Land(1);
    ServerHealth(.9f);
    p.Messages().clear();
    After(1, 50);
    REQUIRE(listener->losses == std::vector<double>{ .5 });
    REQUIRE(std::abs(Health() - .4f) < .000001f);
    RequireCorrection(.4f);
  }
  SECTION("The health packet can lead and two hits cannot make a fracture")
  {
    After(1, 75);
    ServerHealth(.9f);
    ServerHealth(.6f);
    p.Messages().clear();
    Land(1);
    REQUIRE(listener->losses == std::vector<double>{ .25 });
    RequireCorrection(.35f);
    REQUIRE(std::abs(Health() - .35f) < .000001f);
  }
  SECTION("Two impacts can precede the first owner correction")
  {
    Land(1);
    ServerHealth(.9f);
    After(1, 75);
    REQUIRE(std::abs(Health() - .65f) < .000001f);
    p.Messages().clear();
    After(2, 25);
    Land(2, 75);
    const std::vector<double> expected{ .25, .5 };
    REQUIRE(listener->losses == expected);
    REQUIRE(std::abs(Health() - .15f) < .000001f);
    RequireCorrection(.15f);
  }
  SECTION("The next landing can start at the corrected health")
  {
    ServerHealth(.9f);
    Land(1);
    After(1, 75);
    p.Messages().clear();
    Land(2, 65);
    After(2, 15);
    const std::vector<double> expected{ .25, .5 };
    REQUIRE(listener->losses == expected);
    REQUIRE(Health() == .15f);
    REQUIRE(p.Messages().empty());
  }
  SECTION("Two quarter falls cannot borrow a crossed hit")
  {
    ServerHealth(.9f);
    Land(1);
    After(1, 75);
    Land(2, 75);
    After(2, 50);
    const std::vector<double> expected{ .25, .25 };
    REQUIRE(listener->losses == expected);
    REQUIRE(std::abs(Health() - .4f) < .000001f);
  }
  SECTION("Confirmation clears the limit even after a crossed hit")
  {
    ServerHealth(.9f);
    Land(1);
    After(1, 75);
    ChangeHealth(.65f);
    Land(2, 75);
    After(2, 25);
    REQUIRE(listener->losses.size() == 2);
    REQUIRE(std::abs(listener->losses[1] - .4) < .000001);
    REQUIRE(Health() == .25f);
  }
  SECTION("An unseen earlier hit is charged once")
  {
    ServerHealth(.8f);
    Land(1);
    After(1, 51);
    REQUIRE(listener->losses == std::vector<double>{ .49 });
    REQUIRE(std::abs(Health() - .31f) < .000001f);
  }
  SECTION("The client had already seen the hit before the fall")
  {
    ServerHealth(.8f);
    p.Messages().clear();
    Land(1, 80);
    After(1, 30);
    REQUIRE(listener->losses == std::vector<double>{ .5 });
    REQUIRE(Health() == .3f);
    REQUIRE(p.Messages().empty());
  }
  SECTION("Only remaining health can be lost on a lethal landing")
  {
    listener->keepAlive = true;
    ServerHealth(.4f);
    p.Messages().clear();
    After(1, 50);
    Land(1);
    REQUIRE(listener->losses.size() == 1);
    REQUIRE(listener->losses[0] == static_cast<double>(.4f));
    REQUIRE(listener->fallsBeforeDying == 1);
    REQUIRE(Health() == .05f);
    RequireCorrection(.05f);
  }
  SECTION("An owner confirmation retires an old server reduction")
  {
    ServerHealth(.6f);
    ChangeHealth(.6f);
    Land(1);
    After(1, 75);
    REQUIRE(listener->losses.empty());
    REQUIRE(Health() == .6f);
  }
  SECTION("A teleport retires the old server loss")
  {
    ServerHealth(.6f);
    const auto seq = actor->NumberTeleportForOwnClient();
    REQUIRE(seq);
    Land(1, 100, 100, *seq);
    After(1, 75, *seq);
    REQUIRE(listener->losses.empty());
    REQUIRE(Health() == .6f);
  }
}

TEST_CASE_METHOD(FallFixture, "Arrival reads only this owner's current health",
                 "[FallDamage]")
{
  actor->SetPercentages({ .7f, .4f, .5f });
  const auto seq = actor->NumberTeleportForOwnClient();
  REQUIRE(seq);
  const auto idx = actor->GetIdx();
  auto request = [&](uint32_t requested, uint32_t teleport) {
    Send({ { "t", MsgType::FallResync }, { "idx", requested },
           { "teleportSeq", teleport } });
  };
  p.Messages().clear();
  request(idx + 1, *seq);
  request(idx, 0);
  request(idx, *seq + 1);
  REQUIRE(p.Messages().empty());
  After(1, 20, *seq);
  request(idx, *seq);
  RequireCorrection(.7f);
  REQUIRE(Health() == .7f);
  REQUIRE(listener->losses.empty());
  Land(1, 70, 100, *seq);
  REQUIRE(listener->losses == std::vector<double>{ .5 });
  REQUIRE(Health() == .2f);
}

TEST_CASE_METHOD(FallFixture, "Refused fall damage stays refused",
                 "[FallDamage]")
{
  SECTION("God mode")
  {
    actor->SetGodMode(true);
    Land(1);
    After(1, 0);
    actor->SetGodMode(false);
  }
  SECTION("Ghost")
  {
    actor->SetGhost(true);
    After(1, 10);
    Land(1);
    actor->SetGhost(false);
  }
  SECTION("Protection starts and ends between halves")
  {
    Land(1);
    actor->SetGhost(true);
    actor->SetGhost(false);
    After(1, 0);
  }
  SECTION("First half received during protection, second afterwards")
  {
    actor->SetGodMode(true);
    Land(1);
    actor->SetGodMode(false);
    After(1, 0);
  }
  SECTION("Protection cancels a pending health packet")
  {
    After(1, 0);
    actor->SetGodMode(true);
    actor->SetGodMode(false);
    Land(1);
  }
  REQUIRE(Health() == 1.f);
  REQUIRE(listener->losses.empty());
  RequireCorrection(1.f);
  Land(1);
  After(1, 0);
  RequireCorrection(1.f);
  REQUIRE(Health() == 1.f);
  REQUIRE(listener->losses.empty());
  Land(2);
  After(2, 50);
  REQUIRE(listener->losses == std::vector<double>{ .5 });
}

TEST_CASE_METHOD(FallFixture, "The fall is confirmed before the dying decision",
                 "[FallDamage]")
{
  actor->SetPercentages({ .5f, 1.f, 1.f });
  SECTION("Downed floor cannot turn 50 percent into 45 percent")
  {
    listener->keepAlive = true;
    After(1, 0);
    Land(1, 50);
    REQUIRE_FALSE(actor->IsDead());
    REQUIRE(Health() == .05f);
  }
  SECTION("Unprevented death")
  {
    Land(1, 50);
    After(1, 0);
    REQUIRE(actor->IsDead());
  }
  REQUIRE(listener->fallsBeforeDying == 1);
  REQUIRE(listener->losses == std::vector<double>{ .5 });
}

TEST_CASE_METHOD(FallFixture, "Packets cannot borrow a different fall",
                 "[FallDamage]")
{
  Land(1);
  After(2, 75);
  After(1, 0);
  Land(3);
  After(3, 10, 99);
  Send({ { "t", MsgType::FallHealth }, { "idx", actor->GetIdx() + 1 },
         { "seq", 3 }, { "teleportSeq", 0 }, { "after", 10 } });
  REQUIRE(listener->losses.empty());
  REQUIRE(Health() == 1.f);
  Land(3);
  After(3, 50);
  actor->SetPercentages({ 1.f, 1.f, 1.f });
  After(3, 50);
  Land(3);
  REQUIRE(Health() == 1.f);
  REQUIRE(listener->losses == std::vector<double>{ .5 });
}

TEST_CASE("Malformed measurements cannot complete a fall", "[FallDamage]")
{
  FallReports reports;
  using Start = FallReports::Landing;
  const float bad = std::numeric_limits<float>::quiet_NaN();
  CHECK_FALSE(reports.Take(0, Start{ 100, 100 }, {}, 1, false));
  CHECK_FALSE(reports.Take(0, {}, 50.f, 1, false));
  CHECK_FALSE(reports.Take(1, Start{ 100, bad }, {}, 1, false));
  CHECK_FALSE(reports.Take(1, {}, 0.f, 1, false));
  CHECK_FALSE(reports.Take(2, {}, bad, 1, false));
  CHECK_FALSE(reports.Take(2, Start{ 100, 100 }, {}, 1, false));
  CHECK_FALSE(reports.Take(3, Start{ 100, 0 }, {}, 1, false));
  CHECK_FALSE(reports.Take(3, {}, 0.f, 1, false));
  CHECK_FALSE(reports.Take(4, Start{ 110, 100 }, {}, 1, false));
  CHECK_FALSE(reports.Take(4, {}, 0.f, 1, false));
  CHECK_FALSE(reports.Take(5, Start{ 100, 100 }, {}, 1, false));
  CHECK_FALSE(reports.Take(5, {}, -1.f, 1, false));
}

TEST_CASE("Fall numbers can wrap without accepting old packets", "[FallDamage]")
{
  FallReports reports;
  const auto last = std::numeric_limits<uint32_t>::max();
  const FallReports::Landing start{ 100, 100 };
  REQUIRE_FALSE(reports.Take(last, start, {}, 1, false));
  REQUIRE(reports.Take(last, {}, 50.f, 1, false));
  REQUIRE_FALSE(reports.Take(1, {}, 25.f, 1, false));
  REQUIRE_FALSE(reports.Take(last, start, {}, 1, false));
  REQUIRE(reports.Take(1, start, {}, 1, false));
}

TEST_CASE_METHOD(FallFixture, "Restoring an attribute never hides a real fall",
                 "[FallDamage]")
{
  using AV = espm::ActorValue;
  const auto duration = std::chrono::seconds{ 5 };
  SECTION("An unreported loss before landing does not consume the next loss")
  {
    Land(1, 75);
    After(1, 50);
    REQUIRE(listener->losses == std::vector<double>{ .25 });
    REQUIRE(Health() == .5f);
    listener->keepAlive = true;
    Follow(1, 0.f);
    REQUIRE(listener->fallsBeforeDying == 1);
    REQUIRE(listener->losses == std::vector<double>{ .25 });
    REQUIRE(Health() == .05f);
    return;
  }
  SECTION("The server already charged more than this landing")
  {
    actor->SetPercentages({ .4f, 1.f, 1.f });
    Land(1);
    After(1, 60);
    REQUIRE(listener->losses.empty());
    REQUIRE(Health() == .4f);
    listener->keepAlive = true;
    Follow(1, 0.f);
    REQUIRE(Health() == .05f);
    REQUIRE(listener->losses.empty());
    return;
  }
  SECTION("An already paid loss cannot be replayed after health increases")
  {
    actor->SetPercentages({ .4f, 1.f, 1.f });
    Land(1);
    After(1, 60);
    Follow(1, .5f);
    REQUIRE(Health() == .4f);
    actor->SetPercentages({ .8f, 1.f, 1.f });
    Follow(1, .5f);
    REQUIRE(Health() == .8f);
    REQUIRE(listener->losses.empty());
    return;
  }
  SECTION("Stale follow-ups cannot charge any resource")
  {
    auto pay = [&](uint32_t seq, float stamina) {
      Send({ { "t", MsgType::AfterFallValues }, { "idx", actor->GetIdx() },
             { "seq", seq }, { "data", { { "health", .5f }, { "stamina", stamina } } } });
    };
    Land(1);
    After(1, 75);
    pay(2, .1f);
    REQUIRE(actor->GetActorValues().staminaPercentage == 1.f);
    pay(1, .8f);
    REQUIRE(actor->GetActorValues().staminaPercentage == .8f);
    pay(1, .1f);
    REQUIRE(actor->GetActorValues().staminaPercentage == .8f);
    Land(2, 50);
    After(2, 40);
    REQUIRE(actor->NumberTeleportForOwnClient());
    pay(2, .1f);
    REQUIRE(actor->GetActorValues().staminaPercentage == .8f);
    REQUIRE(Health() == .4f);
    return;
  }
  SECTION("A stamina restore cannot hide a separate lethal loss after landing")
  {
    actor->SetPercentages({ .75f, 1.f, 1.f });
    actor->UpdateNextRestorationTime(AV::Stamina, duration);
    REQUIRE(actor->ShouldSkipRestoration(AV::Stamina));
    REQUIRE_FALSE(actor->ShouldSkipRestoration(AV::Health));
    Land(1, 75);
    After(1, 50);
    REQUIRE(listener->losses == std::vector<double>{ .25 });
    REQUIRE(Health() == .5f);

    listener->keepAlive = true;
    ChangeHealth(0.f);
    REQUIRE(listener->fallsBeforeDying == 1);
    REQUIRE(listener->losses == std::vector<double>{ .25 });
    REQUIRE(Health() == .05f);
    return;
  }
  SECTION("Overlapping restores leave the unrelated health sample usable")
  {
    actor->UpdateNextRestorationTime(AV::Stamina, duration);
    actor->UpdateNextRestorationTime(AV::Magicka, duration);
    RawMessageData raw{};
    raw.userId = 0;
    ChangeValuesMessage msg;
    msg.idx = actor->GetIdx();
    msg.data.stamina = .1f;
    msg.data.magicka = .2f;
    msg.data.health = .3f;
    p.GetActionListener().OnChangeValues(raw, msg);
    REQUIRE(Health() == .3f);
    REQUIRE(actor->GetActorValues().staminaPercentage == 1.f);
    REQUIRE(actor->GetActorValues().magickaPercentage == 1.f);
    REQUIRE(listener->losses.empty());
    return;
  }

  actor->UpdateNextRestorationTime(AV::Health, duration);
  REQUIRE(actor->ShouldSkipRestoration(AV::Health));
  SECTION("Only the ordered loss after a confirmed landing can consume restored health")
  {
    actor->SetPercentages({ .75f, 1.f, 1.f });
    Land(1, 75);
    After(1, 50);
    REQUIRE(listener->losses == std::vector<double>{ .25 });
    listener->keepAlive = true;
    ChangeHealth(0.f);
    Follow(2, 0.f);
    REQUIRE(Health() == .5f);
    Follow(1, 0.f);
    REQUIRE(listener->fallsBeforeDying == 1);
    REQUIRE(Health() == .05f);
    Follow(1, .01f);
    REQUIRE(Health() == .05f);
    REQUIRE(listener->losses == std::vector<double>{ .25 });
  }
  SECTION("Ordinary independent damage still applies after the restore window")
  {
    Land(1);
    After(1, 50);
    actor->UpdateNextRestorationTime(AV::Health, duration);
    actor->UpdateNextRestorationTime(AV::Health, std::chrono::seconds{ 0 });
    Follow(1, .25f);
    REQUIRE(Health() == .25f);
  }
  SECTION("A second restore retires the previous landing")
  {
    Land(1);
    After(1, 50);
    actor->SetPercentages({ .75f, 1.f, 1.f });
    actor->UpdateNextRestorationTime(AV::Health, duration);
    Follow(1, .25f);
    REQUIRE(Health() == .75f);
  }
  SECTION("A health restore still protects its value from an older snapshot")
  {
    ChangeHealth(.05f);
    REQUIRE(Health() == 1.f);
    actor->UpdateNextRestorationTime(AV::Health, std::chrono::seconds{ 0 });
    ChangeHealth(.75f);
    REQUIRE(Health() == .75f);
    REQUIRE(listener->losses.empty());
  }
  SECTION("A health restore still allows a confirmed half-health fall")
  {
    Land(1);
    After(1, 50);
    REQUIRE(listener->losses == std::vector<double>{ .50 });
    REQUIRE(Health() == .5f);
  }
  SECTION("A stale starting health cannot spend the restored amount")
  {
    Land(1, 50);
    After(1, 25);
    REQUIRE(listener->losses == std::vector<double>{ .25 });
    REQUIRE(Health() == .75f);
    REQUIRE(p.Messages().size() == 1);
    REQUIRE(p.Messages()[0].j["t"] == MsgType::ChangeValues);
    REQUIRE(p.Messages()[0].j["data"]["health"] == .75f);
    Follow(1, 0.f);
    REQUIRE(Health() == .75f);
  }
  SECTION("A lethal fall from 60 percent stays lethal")
  {
    actor->SetPercentages({ .6f, 1.f, 1.f });
    listener->keepAlive = true;
    After(1, 0);
    Land(1, 60);
    REQUIRE(listener->losses == std::vector<double>{ .6 });
    REQUIRE(listener->fallsBeforeDying == 1);
    REQUIRE(Health() == .05f);
  }
}

TEST_CASE("A partial loss uses the same threshold as a full measurement",
          "[FallDamage]")
{
  // The server has already charged a separate hit. At exactly 90 -> 40
  // subtracting the two stored fractions gives 0.49999997.
  for (unsigned before = 50; before < 100; ++before) {
    CAPTURE(before);
    FallReports reports;
    const auto current = static_cast<float>(before) / 100.f;
    const float after = static_cast<float>(before - 50);
    const FallReports::Landing start{ 100.f, 100.f };
    REQUIRE_FALSE(reports.Take(1, start, {}, current, false));
    const auto exact = reports.Take(1, {}, after, current, false);
    REQUIRE(exact);
    CHECK(exact->loss == .5);
    REQUIRE_FALSE(reports.Take(2, start, {}, current, false));
    const auto smaller = reports.Take(2, {}, after + .01f, current, false);
    REQUIRE(smaller);
    CHECK(smaller->loss < .5);
    const auto below = std::nextafter(current, 0.f);
    REQUIRE_FALSE(reports.Take(3, start, {}, below, false));
    const auto almost = reports.Take(3, {}, after, below, false);
    REQUIRE(almost);
    CHECK(almost->loss < .5);
  }
}

TEST_CASE("A rounded percentage cannot add the last fraction of a point",
          "[FallDamage]")
{
  // In both cases another injury already spent part of the starting health.
  FallReports reports;
  const FallReports::Landing start{ 100.f, 100.f };
  REQUIRE_FALSE(reports.Take(1, start, {}, .75f, false));
  const auto above = reports.Take(
    1, {}, std::nextafter(25.f, 26.f), .75f, false);
  REQUIRE(above);
  CHECK(above->loss < .5);
  REQUIRE_FALSE(reports.Take(2, {}, .000001f, .5f, false));
  const auto remaining = reports.Take(2, start, {}, .5f, false);
  REQUIRE(remaining);
  CHECK(remaining->loss < .5);
}

TEST_CASE_METHOD(FallFixture, "Restores belong to one life and owner",
                 "[FallDamage]")
{
  using AV = espm::ActorValue;
  const auto values = { AV::Health, AV::Magicka, AV::Stamina };
  for (auto av : values) {
    actor->UpdateNextRestorationTime(av, std::chrono::seconds{ 5 });
    REQUIRE(actor->ShouldSkipRestoration(av));
  }
  SECTION("Reconnect")
  {
    p.SetUserActor(0, 0);
    p.SetUserActor(0, player);
  }
  SECTION("Revive")
  {
    actor->SetIsDead(true);
    actor->SetIsDead(false);
  }
  for (auto av : values) {
    REQUIRE_FALSE(actor->ShouldSkipRestoration(av));
  }
  actor->SetPercentages({ 1.f, 1.f, 1.f });
  listener->keepAlive = true;
  After(1, 0);
  Land(1, 75);
  REQUIRE(listener->losses == std::vector<double>{ .75 });
  REQUIRE(Health() == .05f);
}

TEST_CASE_METHOD(FallFixture, "Protection is checked again for a separate injury",
                 "[FallDamage]")
{
  Land(1);
  After(1, 60);
  REQUIRE(Health() == .6f);
  listener->keepAlive = true;
  SECTION("God mode ended")
  {
    actor->SetGodMode(true);
    actor->SetGodMode(false);
  }
  SECTION("Ghost ended")
  {
    actor->SetGhost(true);
    actor->SetGhost(false);
  }
  SECTION("The loss was refused under protection and cannot be replayed")
  {
    actor->SetGhost(true);
    Follow(1, 0);
    actor->SetGhost(false);
    Follow(1, 0);
    REQUIRE(Health() == .6f);
    REQUIRE(listener->losses == std::vector<double>{ .4 });
    return;
  }
  Follow(1, 0);
  REQUIRE(Health() == .05f);
  REQUIRE(listener->losses == std::vector<double>{ .4 });
}
