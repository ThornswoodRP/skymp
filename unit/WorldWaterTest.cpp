#include "TestUtils.hpp"
#include "HeavyArmourSwimming.h"
#include "WorldWater.h"
#include "WorldState.h"
#include <cmath>

TEST_CASE("THORNSWOOD: cell water depths respect recorded water and placed pools",
          "[world-water][espm]")
{
  PartOne server;
  AttachSkyrimFiles(server);
  auto& world = server.worldState;
  // Winking Skeever reports a height of zero but is a dry cell; under its
  // floor is not swimming. Kynareth's pool is a placed activator at z48.
  REQUIRE_FALSE(world.WaterDepth(0x16a0e, { 0, 0, -100 }));
  const auto shallow = world.WaterDepth(0x165a7, { 236, 236, 32 });
  REQUIRE(shallow);
  REQUIRE(*shallow == Catch::Approx(16));
  REQUIRE_FALSE(world.WaterDepth(0x165a7, { 3000, 3000, 32 }));
  // Geirmund's Hall has an actual cell water plane at z0.
  REQUIRE(world.WaterDepth(0xa5a71, { 0, 0, -100 }));
  REQUIRE(*world.WaterDepth(0xa5a71, { 0, 0, -100 }) >= 100);
}

TEST_CASE("THORNSWOOD: scaled and rotated water has a finite actual footprint",
          "[world-water]")
{
  constexpr float halfPi = 1.570796326794897f;
  WorldWater::PlacedWater water{1, {100, 100, 48}, {0, 0, halfPi},
                                2, {-10, -50, 10, 50}};
  REQUIRE(water.SurfaceAt({190, 100, -25}));
  REQUIRE(*water.SurfaceAt({190, 100, -25}) == Catch::Approx(48));
  REQUIRE_FALSE(water.SurfaceAt({100, 190, -25}));
  water.angles = {0, halfPi, 0};
  REQUIRE_FALSE(water.SurfaceAt({100, 100, -25}));
}

TEST_CASE("THORNSWOOD: untrained swimming removes only the worn heavy armour",
          "[world-water][espm]")
{
  PartOne server;
  AttachSkyrimFiles(server);
  auto& world = server.worldState;
  constexpr uint32_t playerId = 0xff000abc;
  world.AddForm(std::make_unique<MpActor>(LocationalData{
    {0, 0, -100}, {}, FormDesc::FromFormId(0xa5a71, world.espmFiles)},
    FormCallbacks::DoNothing(), 0x7), playerId);
  auto& player = world.GetFormAt<MpActor>(playerId);
  player.RegisterProfileId(42);
  constexpr uint32_t iron = 0x12e49, leather = 0x3619e;
  Inventory pack;
  pack.AddItem(iron, 1);
  pack.AddItem(leather, 1);
  player.SetInventory(pack);
  Equipment equipment;
  Inventory::ExtraData worn;
  worn.worn_ = true;
  equipment.inv.entries.emplace_back(iron, 1, worn);
  equipment.inv.entries.emplace_back(leather, 1, worn);
  player.SetEquipment(equipment);
  player.SetPropertyValueDump("thornswoodCharacter", R"({"unlocks":{}})", false, false);
  REQUIRE_FALSE(HeavyArmourSwimming::IsDeepWaterForUntrained(player, 0xa5a71, {0, 0, -100}));
  player.SetPropertyValueDump("thornswoodCharacter", R"({"swimPolicy":1,"unlocks":{}})", false, false);
  REQUIRE_FALSE(HeavyArmourSwimming::IsDeepWaterForUntrained(player, 0xa5a71, {0, 0, 0}));
  REQUIRE(HeavyArmourSwimming::IsDeepWaterForUntrained(player, 0xa5a71, {0, 0, -100}));
  auto edited = player.GetEquipment();
  REQUIRE(HeavyArmourSwimming::UnwearHeavyArmour(world, edited.inv) == std::vector<uint32_t>{iron});
  REQUIRE(edited.inv.entries[0].GetWorn() == Inventory::Worn::None);
  REQUIRE(edited.inv.entries[1].GetWorn() != Inventory::Worn::None);
  REQUIRE(player.GetInventory().ToJson() == pack.ToJson());
  player.SetPropertyValueDump("thornswoodCharacter", R"({"swimPolicy":1,"unlocks":{"swim":1}})", false, false);
  REQUIRE_FALSE(HeavyArmourSwimming::IsDeepWaterForUntrained(player, 0xa5a71, {0, 0, -100}));
}
