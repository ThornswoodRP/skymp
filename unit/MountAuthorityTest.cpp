#include "TestUtils.hpp"
#include "WorldState.h"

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
  REQUIRE_FALSE(server.mounts.Begin(server, first, horse));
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
