// Thornswood #8993. Every game drew its own arrows: the shooter's from the
// shot, everyone else's from replaying the shooter's bow, and each landed
// where that game's own physics put it, so no two screens had the same
// arrows lying around. Now the shooter's game says where its arrow came to
// rest, and the server puts that one arrow there, as an item anybody near
// can see and pick up once. A landing is placed only for an arrow that was
// really shot, so a game cannot make arrows out of nothing.
#include "TestUtils.hpp"
#include <catch2/catch_all.hpp>

#include "MpObjectReference.h"
#include "PartOne.h"
#include <limits>
#include <vector>

PartOne& GetPartOne();

namespace {
constexpr uint32_t kArrowLandedShooter = 0xff000000;
constexpr uint32_t kArrowLandedIronArrow = 0x0001397D; // IronArrow, Skyrim.esm
constexpr uint32_t kArrowLandedHuntingBow =
  0x00013985; // Hunting Bow, Skyrim.esm
constexpr uint32_t kArrowLandedBoundArrow =
  0x0010B0A7; // BoundArrow, Skyrim.esm
constexpr uint32_t kArrowLandedIronDagger = 0x0001397E; // no ammo

std::vector<MpObjectReference*> LandedArrows(PartOne& p, uint32_t baseId)
{
  std::vector<MpObjectReference*> out;
  for (uint32_t id = 0xff000001; id < 0xff000400; ++id) {
    auto r = std::dynamic_pointer_cast<MpObjectReference>(
      p.worldState.LookupFormByIdNoLoad(id));
    if (r && r->GetBaseId() == baseId && !r->IsDeleted() &&
        !r->IsHarvested() && !dynamic_cast<MpActor*>(r.get())) {
      out.push_back(r.get());
    }
  }
  return out;
}

MpActor& ArrowLandedShooter(PartOne& p)
{
  DoConnect(p, 0);
  p.CreateActor(kArrowLandedShooter, { 100, 200, 300 }, 0, 0x3c);
  p.SetUserActor(0, kArrowLandedShooter);
  auto& actor = p.worldState.GetFormAt<MpActor>(kArrowLandedShooter);
  actor.RemoveAllItems();
  return actor;
}

void ArrowLandedShoot(PartOne& p, uint32_t ammoId)
{
  DoMessage(p, 0,
            nlohmann::json{ { "t", MsgType::PlayerBowShot },
                            { "weaponId", kArrowLandedHuntingBow },
                            { "ammoId", ammoId },
                            { "power", 1.0 },
                            { "isSunGazing", false } });
}

void ArrowLandedLand(PartOne& p, uint32_t ammoId, std::vector<float> pos,
                     std::vector<float> rot)
{
  DoMessage(p, 0,
            nlohmann::json{ { "t", MsgType::ArrowLanded },
                            { "ammoId", ammoId },
                            { "pos", pos },
                            { "rot", rot } });
}

void ArrowLandedDone(PartOne& p)
{
  for (auto* arrow : LandedArrows(p, kArrowLandedIronArrow)) {
    arrow->Delete();
  }
  DoDisconnect(p, 0);
  p.DestroyActor(kArrowLandedShooter);
}
}

TEST_CASE("A shot arrow is put where the shooter's game says it landed",
          "[ArrowLandedTest]")
{
  auto& p = GetPartOne();
  auto& shooter = ArrowLandedShooter(p);
  shooter.AddItem(kArrowLandedIronArrow, 3);

  ArrowLandedShoot(p, kArrowLandedIronArrow);
  REQUIRE(shooter.GetInventory().GetItemCount(kArrowLandedIronArrow) == 2);
  REQUIRE(shooter.ArrowsInFlight(kArrowLandedIronArrow) == 1);

  ArrowLandedLand(p, kArrowLandedIronArrow, { 900.f, 1200.f, 310.f },
                  { 10.f, 0.f, 45.f });

  auto arrows = LandedArrows(p, kArrowLandedIronArrow);
  REQUIRE(arrows.size() == 1);
  REQUIRE(arrows[0]->GetPos() == NiPoint3{ 900.f, 1200.f, 310.f });
  REQUIRE(arrows[0]->GetAngle() == NiPoint3{ 10.f, 0.f, 45.f });
  REQUIRE(arrows[0]->GetCellOrWorld() == shooter.GetCellOrWorld());
  REQUIRE(shooter.ArrowsInFlight(kArrowLandedIronArrow) == 0);
  // The arrow left the pack once, at the shot; landing takes nothing more.
  REQUIRE(shooter.GetInventory().GetItemCount(kArrowLandedIronArrow) == 2);

  ArrowLandedDone(p);
}

TEST_CASE("A landing with no arrow in the air puts nothing down",
          "[ArrowLandedTest]")
{
  auto& p = GetPartOne();
  auto& shooter = ArrowLandedShooter(p);
  shooter.AddItem(kArrowLandedIronArrow, 3);

  SECTION("nothing was shot")
  {
    ArrowLandedLand(p, kArrowLandedIronArrow, { 1.f, 2.f, 3.f },
                    { 0.f, 0.f, 0.f });
    REQUIRE(LandedArrows(p, kArrowLandedIronArrow).empty());
  }

  SECTION("one shot lands once, a second landing of it is refused")
  {
    ArrowLandedShoot(p, kArrowLandedIronArrow);
    ArrowLandedLand(p, kArrowLandedIronArrow, { 1.f, 2.f, 3.f },
                    { 0.f, 0.f, 0.f });
    ArrowLandedLand(p, kArrowLandedIronArrow, { 4.f, 5.f, 6.f },
                    { 0.f, 0.f, 0.f });
    REQUIRE(LandedArrows(p, kArrowLandedIronArrow).size() == 1);
  }

  SECTION("an arrow shot of one ammo does not land as another")
  {
    shooter.AddItem(kArrowLandedIronDagger, 1);
    ArrowLandedShoot(p, kArrowLandedIronArrow);
    ArrowLandedLand(p, kArrowLandedIronDagger, { 1.f, 2.f, 3.f },
                    { 0.f, 0.f, 0.f });
    REQUIRE(LandedArrows(p, kArrowLandedIronDagger).empty());
    REQUIRE(shooter.ArrowsInFlight(kArrowLandedIronArrow) == 1);
  }

  SECTION("a bound bow's arrow is the spell's and never lies in the world")
  {
    ArrowLandedShoot(p, kArrowLandedBoundArrow);
    ArrowLandedLand(p, kArrowLandedBoundArrow, { 1.f, 2.f, 3.f },
                    { 0.f, 0.f, 0.f });
    REQUIRE(LandedArrows(p, kArrowLandedBoundArrow).empty());
  }

  SECTION("a landing that is not a place is refused")
  {
    ArrowLandedShoot(p, kArrowLandedIronArrow);
    shooter.PlaceLandedArrow(
      kArrowLandedIronArrow,
      { std::numeric_limits<float>::quiet_NaN(), 0.f, 0.f },
      { 0.f, 0.f, 0.f });
    REQUIRE(LandedArrows(p, kArrowLandedIronArrow).empty());
  }

  ArrowLandedDone(p);
}

TEST_CASE("Several arrows in the air land one each", "[ArrowLandedTest]")
{
  auto& p = GetPartOne();
  auto& shooter = ArrowLandedShooter(p);
  shooter.AddItem(kArrowLandedIronArrow, 5);

  ArrowLandedShoot(p, kArrowLandedIronArrow);
  ArrowLandedShoot(p, kArrowLandedIronArrow);
  ArrowLandedShoot(p, kArrowLandedIronArrow);
  REQUIRE(shooter.ArrowsInFlight(kArrowLandedIronArrow) == 3);
  ArrowLandedLand(p, kArrowLandedIronArrow, { 10.f, 0.f, 0.f },
                  { 0.f, 0.f, 0.f });
  ArrowLandedLand(p, kArrowLandedIronArrow, { 20.f, 0.f, 0.f },
                  { 0.f, 0.f, 0.f });
  REQUIRE(LandedArrows(p, kArrowLandedIronArrow).size() == 2);
  REQUIRE(shooter.ArrowsInFlight(kArrowLandedIronArrow) == 1);

  ArrowLandedDone(p);
}
