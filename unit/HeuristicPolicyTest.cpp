#include "TestUtils.hpp"
#include <catch2/catch_all.hpp>

#include "MpActor.h"
#include "script_compatibility_policies/HeuristicPolicy.h"
#include "script_objects/MpFormGameObject.h"

TEST_CASE("HeuristicPolicy", "[HeuristicPolicy]")
{
  auto logger = std::make_shared<spdlog::logger>("empty logger");
  WorldState wst;
  HeuristicPolicy policy(&wst);

  MpActor actor(LocationalData(), FormCallbacks::DoNothing());
  MpFormGameObject actorGameObject(&actor);
  VarValue actorVarValue(&actorGameObject);

  std::vector<VarValue> args = { actorVarValue };

  REQUIRE_THROWS_WITH(policy.GetDefaultActor("", "", 0),
                      Catch::Matchers::ContainsSubstring(
                        "Invalid stackId was passed to GetDefaultActor (0)"));

  policy.SetDefaultActor(0, nullptr);
  REQUIRE(policy.GetDefaultActor("", "", 0) == nullptr);

  policy.BeforeSendPapyrusEvent(nullptr, "OnACTivatE", args.data(),
                                args.size(), 0, nullptr);

  REQUIRE(policy.GetDefaultActor("", "", 0) == &actor);
}

// THORNSWOOD (Thornswood #8192). OnLoad names no actor, so Game.GetPlayer()
// in a CritterSpawn's OnLoad had nobody to answer. The person whose arrival
// loaded the object is the event's actor when the form and the arguments
// name none, and an actor they do name still comes first.
TEST_CASE("HeuristicPolicy falls back to the event's own actor",
          "[HeuristicPolicy]")
{
  WorldState wst;
  HeuristicPolicy policy(&wst);

  MpActor visitor(LocationalData(), FormCallbacks::DoNothing());
  MpActor activator(LocationalData(), FormCallbacks::DoNothing());
  MpFormGameObject activatorGameObject(&activator);
  std::vector<VarValue> args = { VarValue(&activatorGameObject) };

  policy.BeforeSendPapyrusEvent(nullptr, "OnLoad", nullptr, 0, 1, &visitor);
  REQUIRE(policy.GetDefaultActor("Game", "GetPlayer", 1) == &visitor);
  REQUIRE(policy.FindDefaultActor(1) == &visitor);

  policy.BeforeSendPapyrusEvent(nullptr, "OnActivate", args.data(),
                                args.size(), 2, &visitor);
  REQUIRE(policy.GetDefaultActor("Game", "GetPlayer", 2) == &activator);

  // OnInit on no form (a quest's) with nobody given has no actor.
  policy.BeforeSendPapyrusEvent(nullptr, "OnInit", nullptr, 0, 3, nullptr);
  REQUIRE(policy.FindDefaultActor(3) == nullptr);
  REQUIRE(policy.FindDefaultActor(99) == nullptr);
}

// Thornswood #10116. Yngol Barrow starts when the entrant equals
// Game.GetPlayer(). A placed NPC and a player's character both trigger
// the box, but the NPC must not pass that test.
TEST_CASE("A trigger tells its entrant apart from the player",
          "[HeuristicPolicy]")
{
  WorldState world;
  HeuristicPolicy policy(&world);
  world.AddForm(std::make_unique<MpActor>(
                  LocationalData(), FormCallbacks::DoNothing()),
                0xff000001);
  auto& player = world.GetFormAt<MpActor>(0xff000001);
  player.RegisterProfileId(42);
  MpActor npc(LocationalData(), FormCallbacks::DoNothing());

  for (const char* event : { "OnTriggerEnter", "OnTrigger", "OnTriggerLeave" }) {
    MpFormGameObject actor(&npc);
    VarValue arg(&actor);
    policy.BeforeSendPapyrusEvent(nullptr, event, &arg, 1, 0, nullptr);
    CHECK(policy.FindDefaultActor(0) == &npc);
    CHECK(policy.GetDefaultActor("Game", "GetPlayer", 0) == nullptr);
    CHECK(policy.GetDefaultActor("Actor", "GetLevel", 0) == &npc);

    MpFormGameObject person(&player);
    arg = VarValue(&person);
    policy.BeforeSendPapyrusEvent(nullptr, event, &arg, 1, 0, nullptr);
    CHECK(policy.GetDefaultActor("Game", "GetPlayer", 0) == &player);
  }
}
