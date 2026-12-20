#include "FerryDeckPose.h"
#include <catch2/catch_all.hpp>
#include <limits>

TEST_CASE("Ferry passengers retain their upright deck-local position", "[FerryDeck]")
{
  const NiPoint3 before{ 100, 200, 10 }, after{ 500, 600, 30 };
  const NiPoint3 lo{ -20, -50, 0 }, hi{ 20, 50, 20 };
  const auto moved = FerryDeckPose::CarryPosition({ 105, 220, 15 },
    before, 0, after, 90, lo, hi);
  REQUIRE(moved);
  CHECK(moved->x == Catch::Approx(520));
  CHECK(moved->y == Catch::Approx(595));
  CHECK(moved->z == Catch::Approx(35));
  const auto inverse = FerryDeckPose::CarryPosition(*moved,
    after, 90, before, 0, lo, hi);
  REQUIRE(inverse);
  CHECK(inverse->x == Catch::Approx(105));
  CHECK(inverse->y == Catch::Approx(220));
  CHECK(inverse->z == Catch::Approx(15));
  CHECK_FALSE(FerryDeckPose::CarryPosition({ 130, 220, 15 }, before, 0,
    after, 90, lo, hi));
  CHECK_FALSE(FerryDeckPose::CarryPosition({ 100, 200, 40 }, before, 0,
    after, 90, lo, hi));
  CHECK_FALSE(FerryDeckPose::CarryPosition(before, before, 0, after, 90, hi, lo));
  const float nan = std::numeric_limits<float>::quiet_NaN();
  CHECK_FALSE(FerryDeckPose::CarryPosition(before, before, 0, after, nan, lo, hi));
  CHECK_FALSE(FerryDeckPose::CarryPosition({ nan, 0, 0 }, before, 0, after, 90, lo, hi));
  CHECK_FALSE(FerryDeckPose::ValidPosition({ 1e10f, 0, 0 }));
  CHECK_FALSE(FerryDeckPose::ValidYaw(360));
}
TEST_CASE("Only measured ferry boat base records can be authored dynamically", "[FerryDeck]")
{
  using FerryDeckPose::ApprovedBase;
  CHECK(ApprovedBase("Skyrim.esm", 0x50368, "ShipRowBoat01"));
  CHECK(ApprovedBase("Skyrim.esm", 0x97ed4, "ShipLongBoat02"));
  CHECK(ApprovedBase("Thornswood-Content.esp", 0x29010, "ThornswoodFerryDeckSmall"));
  CHECK(ApprovedBase("Thornswood-Content.esp", 0x29011, "ThornswoodFerryDeckLarge"));
  CHECK_FALSE(ApprovedBase("Skyrim.esm", 0x97ed4, "ShipRowBoat01"));
  CHECK_FALSE(ApprovedBase("Other.esp", 0x50368, "ShipRowBoat01"));
  CHECK_FALSE(ApprovedBase("Thornswood-Content.esp", 0x29012, "ThornswoodFerryDeckOther"));
}
