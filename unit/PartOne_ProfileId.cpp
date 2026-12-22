#include "TestUtils.hpp"
#include <catch2/catch_all.hpp>

TEST_CASE("Should return 0 for invalid/unexisting profileId", "[ProfileId]")
{
  PartOne p;
  REQUIRE(p.GetActorsByProfileId(-1).empty());
  REQUIRE(p.GetActorsByProfileId(0).empty());
}

TEST_CASE("Should find a correct actor by profileId", "[ProfileId]")
{

  PartOne p;
  REQUIRE(p.GetActorsByProfileId(20).empty());
  p.CreateActor(0xff000000, { 1, 2, 3 }, 4, 0x3c, ProfileId(20));
  REQUIRE(p.GetActorsByProfileId(20) == std::set<uint32_t>({ 0xff000000 }));
  p.CreateActor(0xff000001, { 1, 2, 3 }, 4, 0x3c, ProfileId(20));
  REQUIRE(p.GetActorsByProfileId(20) ==
          std::set<uint32_t>({ 0xff000000, 0xff000001 }));
}

// Thornswood #9567. A character destroyed in the running world (deleted at
// the character choice) leaves the profile index with it; until this the
// index kept its id, and the gamemode was handed an id that no longer exists.
TEST_CASE("A destroyed or deleted character leaves the profile index",
          "[ProfileId]")
{
  PartOne p;
  p.CreateActor(0xff000000, { 1, 2, 3 }, 4, 0x3c, ProfileId(20));
  p.CreateActor(0xff000001, { 1, 2, 3 }, 4, 0x3c, ProfileId(20));
  p.CreateActor(0xff000002, { 1, 2, 3 }, 4, 0x3c, ProfileId(21));

  p.DestroyActor(0xff000000);
  REQUIRE(p.GetActorsByProfileId(20) == std::set<uint32_t>({ 0xff000001 }));

  p.worldState.GetFormAt<MpActor>(0xff000001).Delete();
  REQUIRE(p.GetActorsByProfileId(20).empty());
  p.DestroyActor(0xff000001);
  REQUIRE(p.GetActorsByProfileId(20).empty());
  REQUIRE(p.GetActorsByProfileId(21) == std::set<uint32_t>({ 0xff000002 }));
}
