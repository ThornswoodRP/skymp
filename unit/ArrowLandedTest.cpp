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
constexpr uint32_t kShooter = 0xff000000;
constexpr uint32_t kIronArrow = 0x0001397D;  // IronArrow, Skyrim.esm
constexpr uint32_t kHuntingBow = 0x00013985; // Hunting Bow, Skyrim.esm
constexpr uint32_t kBoundArrow = 0x0010B0A7; // BoundArrow, Skyrim.esm
constexpr uint32_t kIronDagger = 0x0001397E; // no ammo

std::vector<MpObjectReference*> Arrows(PartOne& p, uint32_t baseId)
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

MpActor& Shooter(PartOne& p)
{
  DoConnect(p, 0);
  p.CreateActor(kShooter, { 100, 200, 300 }, 0, 0x3c);
  p.SetUserActor(0, kShooter);
  auto& actor = p.worldState.GetFormAt<MpActor>(kShooter);
  actor.RemoveAllItems();
  return actor;
}

void Shoot(PartOne& p, uint32_t ammoId)
{
  DoMessage(p, 0,
            nlohmann::json{ { "t", MsgType::PlayerBowShot },
                            { "weaponId", kHuntingBow },
                            { "ammoId", ammoId },
                            { "power", 1.0 },
                            { "isSunGazing", false } });
}

void Land(PartOne& p, uint32_t ammoId, std::vector<float> pos,
          std::vector<float> rot)
{
  DoMessage(p, 0,
            nlohmann::json{ { "t", MsgType::ArrowLanded },
                            { "ammoId", ammoId },
                            { "pos", pos },
                            { "rot", rot } });
}

void Done(PartOne& p)
{
  for (auto* arrow : Arrows(p, kIronArrow)) {
    arrow->Delete();
  }
  DoDisconnect(p, 0);
  p.DestroyActor(kShooter);
}
}

TEST_CASE("A shot arrow is put where the shooter's game says it landed",
          "[ArrowLandedTest]")
{
  auto& p = GetPartOne();
  auto& shooter = Shooter(p);
  shooter.AddItem(kIronArrow, 3);

  Shoot(p, kIronArrow);
  REQUIRE(shooter.GetInventory().GetItemCount(kIronArrow) == 2);
  REQUIRE(shooter.ArrowsInFlight(kIronArrow) == 1);

  Land(p, kIronArrow, { 900.f, 1200.f, 310.f }, { 10.f, 0.f, 45.f });

  auto arrows = Arrows(p, kIronArrow);
  REQUIRE(arrows.size() == 1);
  REQUIRE(arrows[0]->GetPos() == NiPoint3{ 900.f, 1200.f, 310.f });
  REQUIRE(arrows[0]->GetAngle() == NiPoint3{ 10.f, 0.f, 45.f });
  REQUIRE(arrows[0]->GetCellOrWorld() == shooter.GetCellOrWorld());
  REQUIRE(shooter.ArrowsInFlight(kIronArrow) == 0);
  // The arrow left the pack once, at the shot; landing takes nothing more.
  REQUIRE(shooter.GetInventory().GetItemCount(kIronArrow) == 2);

  Done(p);
}

TEST_CASE("A landing with no arrow in the air puts nothing down",
          "[ArrowLandedTest]")
{
  auto& p = GetPartOne();
  auto& shooter = Shooter(p);
  shooter.AddItem(kIronArrow, 3);

  SECTION("nothing was shot")
  {
    Land(p, kIronArrow, { 1.f, 2.f, 3.f }, { 0.f, 0.f, 0.f });
    REQUIRE(Arrows(p, kIronArrow).empty());
  }

  SECTION("one shot lands once, a second landing of it is refused")
  {
    Shoot(p, kIronArrow);
    Land(p, kIronArrow, { 1.f, 2.f, 3.f }, { 0.f, 0.f, 0.f });
    Land(p, kIronArrow, { 4.f, 5.f, 6.f }, { 0.f, 0.f, 0.f });
    REQUIRE(Arrows(p, kIronArrow).size() == 1);
  }

  SECTION("an arrow shot of one ammo does not land as another")
  {
    shooter.AddItem(kIronDagger, 1);
    Shoot(p, kIronArrow);
    Land(p, kIronDagger, { 1.f, 2.f, 3.f }, { 0.f, 0.f, 0.f });
    REQUIRE(Arrows(p, kIronDagger).empty());
    REQUIRE(shooter.ArrowsInFlight(kIronArrow) == 1);
  }

  SECTION("a bound bow's arrow is the spell's and never lies in the world")
  {
    Shoot(p, kBoundArrow);
    Land(p, kBoundArrow, { 1.f, 2.f, 3.f }, { 0.f, 0.f, 0.f });
    REQUIRE(Arrows(p, kBoundArrow).empty());
  }

  SECTION("a landing that is not a place is refused")
  {
    Shoot(p, kIronArrow);
    shooter.PlaceLandedArrow(
      kIronArrow, { std::numeric_limits<float>::quiet_NaN(), 0.f, 0.f },
      { 0.f, 0.f, 0.f });
    REQUIRE(Arrows(p, kIronArrow).empty());
  }

  Done(p);
}

TEST_CASE("Several arrows in the air land one each", "[ArrowLandedTest]")
{
  auto& p = GetPartOne();
  auto& shooter = Shooter(p);
  shooter.AddItem(kIronArrow, 5);

  Shoot(p, kIronArrow);
  Shoot(p, kIronArrow);
  Shoot(p, kIronArrow);
  REQUIRE(shooter.ArrowsInFlight(kIronArrow) == 3);
  Land(p, kIronArrow, { 10.f, 0.f, 0.f }, { 0.f, 0.f, 0.f });
  Land(p, kIronArrow, { 20.f, 0.f, 0.f }, { 0.f, 0.f, 0.f });
  REQUIRE(Arrows(p, kIronArrow).size() == 2);
  REQUIRE(shooter.ArrowsInFlight(kIronArrow) == 1);

  Done(p);
}
