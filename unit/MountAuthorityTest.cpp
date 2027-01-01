#include "ActionListener.h"
#include "TestUtils.hpp"
#include "UpdateMovementMessage.h"
#include "WorldState.h"
#include <algorithm>
#include <limits>

TEST_CASE("THORNSWOOD: a horse has one trained rider and a separate saddle combat skill",
          "[mount-authority][espm]")
{
  PartOne server;
  AttachSkyrimFiles(server);
  auto& world = server.worldState;
  constexpr uint32_t firstId = 0xff000a11, secondId = 0xff000a12, horseId = 0xff000a13;
  server.CreateActor(firstId, {0, 0, 0}, 0, 0x3c, 44);
  server.CreateActor(secondId, {5, 0, 0}, 0, 0x3c, 45);
  world.AddForm(std::make_unique<MpActor>(LocationalData{{10, 0, 0}, {}, FormDesc::Tamriel()},
    FormCallbacks::DoNothing(), 0x68d04), horseId);
  DoConnect(server, 0);
  DoConnect(server, 1);
  server.SetUserActor(0, firstId);
  server.SetUserActor(1, secondId);
  auto& first = world.GetFormAt<MpActor>(firstId);
  auto& second = world.GetFormAt<MpActor>(secondId);
  auto& horse = world.GetFormAt<MpActor>(horseId);
  const auto set = [](MpActor& actor, const char* state) {
    actor.SetPropertyValueDump("thornswoodCharacter", state, false, false);
  };
  REQUIRE(server.mounts.EnabledHorse(horse));
  set(first, R"({"mountPolicy":1,"unlocks":{}})");
  server.Messages().clear();
  REQUIRE_FALSE(server.mounts.Begin(server, first, horse));
  REQUIRE_FALSE(server.mounts.HoldsHorse(horseId));
  server.Tick();
  size_t notices = 0;
  for (const auto& message : server.Messages()) {
    if (message.userId == 0 && message.j["t"] == MsgType::SpSnippet &&
        message.j["class"] == "Debug" && message.j["function"] == "Notification" &&
        message.j["arguments"][0] == "Horse riding skill required.") {
      ++notices;
    }
  }
  CHECK(notices == 1);
  set(first, R"({"mountPolicy":1,"unlocks":{"ride":1}})");
  set(second, R"({"mountPolicy":1,"unlocks":{"ride":1,"saddle":2}})");
  REQUIRE(server.mounts.Begin(server, first, horse));
  REQUIRE_FALSE(server.mounts.Begin(server, second, horse));
  REQUIRE_FALSE(server.mounts.Confirm(server, second, horseId));
  REQUIRE_FALSE(server.mounts.CanAttack(first));
  REQUIRE(server.mounts.Confirm(server, first, horseId));
  REQUIRE(server.mounts.IsMounted(firstId));
  REQUIRE_FALSE(server.mounts.CanAttack(first));
  REQUIRE_FALSE(server.mounts.Confirm(server, first, 0));
  REQUIRE_FALSE(server.mounts.HoldsHorse(horseId));
  REQUIRE(server.mounts.Begin(server, second, horse));
  REQUIRE(server.mounts.Confirm(server, second, horseId));
  REQUIRE(server.mounts.CanAttack(second));
  server.SetUserActor(1, 0);
  REQUIRE_FALSE(server.mounts.HoldsHorse(horseId));
  REQUIRE_FALSE(server.mounts.IsMounted(secondId));
  REQUIRE(server.mounts.Begin(server, first, horse));
  REQUIRE(server.mounts.Confirm(server, first, horseId));
  first.InvalidateRuntimeIdentity();
  server.mounts.Tick(server);
  REQUIRE_FALSE(server.mounts.HoldsHorse(horseId));
  REQUIRE(first.GetSessionPropertyValueDump("thornswoodMount") == "null");
  REQUIRE(horse.GetSessionPropertyValueDump("thornswoodRider") == "null");
  set(first, R"({"mountPolicy":1,"mountTest":{"ride":true,"saddle":false},"unlocks":{}})");
  REQUIRE(server.mounts.Begin(server, first, horse));
  REQUIRE(server.mounts.Confirm(server, first, horseId));
  REQUIRE_FALSE(server.mounts.CanAttack(first));
  REQUIRE_FALSE(first.HasSkillUnlock("ride"));
  set(first, R"({"mountPolicy":1,"mountTest":{"ride":true,"saddle":true},"unlocks":{}})");
  REQUIRE(server.mounts.CanAttack(first));
  REQUIRE_FALSE(first.HasSkillUnlock("saddle"));
}

// Thornswood #10234. The horse was put at its rider's place, the saddle, and
// the rider's own game lifted it there with the rider on it, over and over:
// 100,000 units into the sky in four minutes on 23 Dec 2026.
TEST_CASE("THORNSWOOD: a ridden horse is at its own place, not its rider's",
          "[mount-authority][espm]")
{
  PartOne server;
  AttachSkyrimFiles(server);
  auto& world = server.worldState;
  // The horse the plugins place at Whiterun's stables.
  constexpr uint32_t riderId = 0xff000a21, otherId = 0xff000a22, horseId = 0x68d74;
  constexpr float saddle = 60.f;
  server.CreateActor(riderId, {0, 0, saddle}, 0, 0x3c, 44);
  server.CreateActor(otherId, {5, 0, 0}, 0, 0x3c, 45);
  world.AddForm(std::make_unique<MpActor>(LocationalData{{0, 0, 0}, {}, FormDesc::Tamriel()},
    FormCallbacks::DoNothing(), 0x68d04), horseId);
  DoConnect(server, 0);
  DoConnect(server, 1);
  server.SetUserActor(0, riderId);
  server.SetUserActor(1, otherId);
  auto& rider = world.GetFormAt<MpActor>(riderId);
  auto& horse = world.GetFormAt<MpActor>(horseId);
  rider.SetPropertyValueDump("thornswoodCharacter",
    R"({"mountPolicy":1,"unlocks":{"ride":1}})", false, false);

  uint32_t seq = 100;
  std::string runMode = "Running";
  const auto move = [&](Networking::UserId user, MpActor& actor, NiPoint3 pos,
                        std::optional<uint32_t> moveSeq = std::nullopt,
                        uint32_t place = 0x3c) {
    RawMessageData raw{};
    raw.userId = user;
    UpdateMovementMessage message;
    message.idx = actor.GetIdx();
    message.data.worldOrCell = place;
    message.data.pos = { pos.x, pos.y, pos.z };
    message.data.runMode = runMode;
    message.data.speed = 100;
    message.data.moveSeq = moveSeq ? *moveSeq : ++seq;
    server.GetActionListener().OnUpdateMovement(raw, message);
  };

  move(0, horse, {10, 0, 0});
  CHECK(horse.GetPos() == NiPoint3{0, 0, 0}); // nobody's yet
  REQUIRE(server.mounts.Begin(server, rider, horse));
  // From the server's yes on, as the rider's game has it (FormView).
  move(0, horse, {10, 0, 0});
  CHECK(horse.GetPos() == NiPoint3{10, 0, 0});
  move(0, horse, {0, 0, 0});
  REQUIRE(server.mounts.Confirm(server, rider, horseId));

  server.Messages().clear();
  for (int i = 1; i <= 20; ++i) {
    move(0, rider, {50.f * i, 0, saddle});
    CHECK(horse.GetPos() == NiPoint3{50.f * (i - 1), 0, 0});
    move(0, horse, {50.f * i, 0, 0});
    CHECK(horse.GetPos() == NiPoint3{50.f * i, 0, 0});
    CHECK(rider.GetPos() == NiPoint3{50.f * i, 0, saddle});
  }
  // A blow from a running horse is one at a gallop (Thornswood #9823).
  CHECK(server.mounts.IsGalloping(riderId));
  runMode = "Walking";
  move(0, horse, {1000, 0, 0});
  CHECK_FALSE(server.mounts.IsGalloping(riderId));
  runMode = "Sprinting";
  move(0, horse, {1000, 0, 0});
  CHECK(server.mounts.IsGalloping(riderId));
  runMode = "Running";
  // The horse is not a hosted NPC, so its rider is not told to stop.
  CHECK(std::none_of(server.Messages().begin(), server.Messages().end(),
    [](const PartOne::Message& m) { return m.j["t"] == MsgType::HostStop; }));

  const NiPoint3 place{1000, 0, 0};
  move(1, horse, {1010, 0, 0}, 5000);
  CHECK(horse.GetPos() == place); // somebody else
  move(0, horse, {1010, 0, 0}, 101);
  CHECK(horse.GetPos() == place); // overtaken on the way
  move(0, horse, {1000, 0, 5000});
  CHECK(horse.GetPos() == place); // not under its rider
  move(0, horse, {1010, 0, 0}, std::nullopt, 0x1a26f);
  CHECK(horse.GetPos() == place); // another place
  move(0, horse, {std::numeric_limits<float>::quiet_NaN(), 0, 0});
  CHECK(horse.GetPos() == place);
  CHECK(server.mounts.IsMounted(riderId));

  // Leaving the game on the horse: both stay where they stopped.
  server.SetUserActor(0, 0);
  CHECK_FALSE(server.mounts.IsGalloping(riderId));
  CHECK_FALSE(server.mounts.HoldsHorse(horseId));
  CHECK(horse.GetPos() == place);
  CHECK(rider.GetPos() == NiPoint3{1000, 0, saddle});

  // A game started again counts its moves from one.
  server.SetUserActor(0, riderId);
  REQUIRE(server.mounts.Begin(server, rider, horse));
  REQUIRE(server.mounts.Confirm(server, rider, horseId));
  move(0, horse, {1010, 0, 0}, 1);
  CHECK(horse.GetPos() == NiPoint3{1010, 0, 0});
}
