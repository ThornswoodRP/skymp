// THORNSWOOD PATCH (Thornswood #9823). The skill tree's Combat and Stealth
// perks change a hit the server works out: the gamemode writes what they
// come to as the hitMods property, and TES5DamageFormula applies each one at
// the hit it is about (HitMods.h). These check each name, the refusals, and
// that the per-point values the tree writes as valueAdds change a blow.
#include "TestUtils.hpp"
#include <catch2/catch_all.hpp>

#include "ActorCombatValues.h"
#include "HitData.h"
#include "HitMods.h"
#include "formulas/TES5DamageFormula.h"

#include <chrono>
#include <limits>
#include <stdexcept>
#include <vector>

PartOne& GetPartOne();

namespace {
using namespace std::chrono_literals;

constexpr uint32_t kModsIronDagger = 0x1397e;  // 4 damage, OneHandDagger
constexpr uint32_t kModsIronSword = 0x12eb7;   // 7 damage, OneHandSword
constexpr uint32_t kModsHuntingBow = 0x13985;  // 7 damage, Bow
constexpr uint32_t kModsIronArrow = 0x1397d;   // 8 damage
constexpr uint32_t kModsIronShield = 0x12eb6;  // a heavy shield
constexpr uint32_t kModsIronCuirass = 0x12e49; // heavy, body
constexpr uint32_t kModsIronHelmet = 0x12e4d;  // heavy, head
constexpr uint32_t kModsHideBoots = 0x13910;   // light, feet

Inventory::Entry ModsWorn(uint32_t baseId, bool left = false)
{
  Inventory::ExtraData extra;
  if (left) {
    extra.wornLeft = true;
  } else {
    extra.worn_ = true;
  }
  return Inventory::Entry(baseId, 1, extra);
}

// Two people of the Player record, the first a user's, on a clock the test
// moves.
struct ModsPair
{
  explicit ModsPair(PartOne& p_)
    : p(p_)
  {
    p.worldState.SetTimerClock([this] { return time; });
    DoConnect(p, 0);
    p.CreateActor(0xff000e00, { 0, 0, 0 }, 0, 0x3c);
    p.SetUserActor(0, 0xff000e00);
    p.CreateActor(0xff000e01, { 0, 0, 0 }, 0, 0x3c);
    attacker = &p.worldState.GetFormAt<MpActor>(0xff000e00);
    target = &p.worldState.GetFormAt<MpActor>(0xff000e01);
    Wear(*attacker, {});
    Wear(*target, {});
  }

  ~ModsPair()
  {
    p.DestroyActor(0xff000e00);
    p.DestroyActor(0xff000e01);
    DoDisconnect(p, 0);
    p.worldState.SetTimerClock({});
  }

  static void Wear(MpActor& actor, std::vector<Inventory::Entry> entries)
  {
    Equipment eq;
    eq.inv.entries = std::move(entries);
    actor.SetEquipment(eq);
  }

  float Blow(const HitData& hit) const
  {
    return DamageFormulaWithoutCriticals().CalculateDamage(*attacker, *target,
                                                           hit);
  }

  static HitData Hit(uint32_t source)
  {
    HitData hit;
    hit.source = source;
    return hit;
  }

  PartOne& p;
  std::chrono::system_clock::time_point time =
    std::chrono::system_clock::now();
  MpActor* attacker = nullptr;
  MpActor* target = nullptr;
};
}

TEST_CASE("THORNSWOOD: hitMods takes only its own names and fair numbers",
          "[HitMods]")
{
  const auto mods = HitMods::FromNames(
    { { "sneakAttackMult", 1.5 }, { "afterBlockSeconds", 2 } });
  REQUIRE(mods.size() == 2);
  REQUIRE(mods.at("sneakAttackMult") == Catch::Approx(1.5f));
  REQUIRE(HitMods::Names().size() == 9);

  REQUIRE_THROWS_AS(HitMods::FromNames({ { "noSuchMod", 1 } }),
                    std::runtime_error);
  REQUIRE_THROWS_AS(HitMods::FromNames({ { "sneakAttackMult", -1 } }),
                    std::runtime_error);
  REQUIRE_THROWS_AS(
    HitMods::FromNames(
      { { "sneakAttackMult", std::numeric_limits<double>::infinity() } }),
    std::runtime_error);
  REQUIRE_THROWS_AS(
    HitMods::FromNames(
      { { "afterBlockMult", std::numeric_limits<double>::quiet_NaN() } }),
    std::runtime_error);

  ModsPair t(GetPartOne());
  REQUIRE(HitMods::Of(*t.attacker, HitMods::kSneakAttackMult, 1.f) == 1.f);
  t.attacker->SetGamemodeHitMods(mods);
  REQUIRE(HitMods::Of(*t.attacker, HitMods::kSneakAttackMult, 1.f) ==
          Catch::Approx(1.5f));
  t.attacker->SetGamemodeHitMods({});
  REQUIRE(HitMods::Of(*t.attacker, HitMods::kSneakAttackMult, 1.f) == 1.f);
}

TEST_CASE("THORNSWOOD: Backstab and Assassin multiply a sneak attack",
          "[HitMods][TES5DamageFormula]")
{
  ModsPair t(GetPartOne());
  ModsPair::Wear(*t.attacker, { ModsWorn(kModsIronDagger) });
  t.attacker->SetAnimationVariableBool(
    AnimationVariableBool::kVariable_IsSneaking, true);
  auto hit = ModsPair::Hit(kModsIronDagger);
  hit.isSneakAttack = true;
  const float sneak = t.Blow(hit);
  hit.isSneakAttack = false;
  const float plain = t.Blow(hit);
  REQUIRE(sneak == Catch::Approx(plain * 3.f));

  // Backstab, five points: a sneak attack half again; a blow that is not a
  // sneak attack is not changed.
  t.attacker->SetGamemodeHitMods(
    HitMods::FromNames({ { "sneakAttackMult", 1.5 } }));
  REQUIRE(t.Blow(hit) == Catch::Approx(plain));
  hit.isSneakAttack = true;
  REQUIRE(t.Blow(hit) == Catch::Approx(sneak * 1.5f));

  // Assassin: a dagger's sneak attack three times more again.
  t.attacker->SetGamemodeHitMods(HitMods::FromNames(
    { { "sneakAttackMult", 1.5 }, { "daggerSneakAttackMult", 3 } }));
  REQUIRE(t.Blow(hit) == Catch::Approx(sneak * 1.5f * 3.f));

  // ... and only a dagger's.
  ModsPair::Wear(*t.attacker, { ModsWorn(kModsIronSword) });
  auto sword = ModsPair::Hit(kModsIronSword);
  sword.isSneakAttack = true;
  const float swordSneak = t.Blow(sword);
  t.attacker->SetGamemodeHitMods(
    HitMods::FromNames({ { "sneakAttackMult", 1.5 } }));
  REQUIRE(swordSneak == Catch::Approx(t.Blow(sword)));
}

TEST_CASE("THORNSWOOD: Shield Wall stops a blocked arrow, with a shield or "
          "without",
          "[HitMods][TES5DamageFormula]")
{
  ModsPair t(GetPartOne());
  ModsPair::Wear(*t.attacker,
                 { ModsWorn(kModsHuntingBow), ModsWorn(kModsIronArrow) });
  auto shot = ModsPair::Hit(kModsHuntingBow);
  shot.isHitBlocked = true;
  REQUIRE(t.Blow(shot) > 0.f);

  t.target->SetGamemodeHitMods(
    HitMods::FromNames({ { "blockStopsShots", 1 } }));
  REQUIRE(t.Blow(shot) == 0.f);
  ModsPair::Wear(*t.target, { ModsWorn(kModsIronShield, true) });
  REQUIRE(t.Blow(shot) == 0.f);

  // An arrow that was not blocked lands, and a blocked blow is blocked as
  // before.
  shot.isHitBlocked = false;
  REQUIRE(t.Blow(shot) > 0.f);
  ModsPair::Wear(*t.attacker, { ModsWorn(kModsIronDagger) });
  auto blow = ModsPair::Hit(kModsIronDagger);
  blow.isHitBlocked = true;
  const float withShieldWall = t.Blow(blow);
  t.target->SetGamemodeHitMods({});
  REQUIRE(t.Blow(blow) == Catch::Approx(withShieldWall));
  REQUIRE(withShieldWall > 0.f);
}

TEST_CASE("THORNSWOOD: Juggernaut takes a part off what lands on a whole "
          "heavy set",
          "[HitMods][TES5DamageFormula]")
{
  ModsPair t(GetPartOne());
  ModsPair::Wear(*t.attacker, { ModsWorn(kModsIronDagger) });
  const auto blow = ModsPair::Hit(kModsIronDagger);

  ModsPair::Wear(*t.target,
                 { ModsWorn(kModsIronCuirass), ModsWorn(kModsIronHelmet) });
  const float heavy = t.Blow(blow);
  t.target->SetGamemodeHitMods(
    HitMods::FromNames({ { "heavySetIncomingMult", 0.9 } }));
  REQUIRE(t.Blow(blow) == Catch::Approx(heavy * 0.9f));

  // Light boots with it: not a heavy set.
  ModsPair::Wear(*t.target,
                 { ModsWorn(kModsIronCuirass), ModsWorn(kModsIronHelmet),
                   ModsWorn(kModsHideBoots) });
  const float mixed = t.Blow(blow);
  t.target->SetGamemodeHitMods({});
  REQUIRE(t.Blow(blow) == Catch::Approx(mixed));

  // No cuirass: not a set.
  ModsPair::Wear(*t.target, { ModsWorn(kModsIronHelmet) });
  const float helmet = t.Blow(blow);
  t.target->SetGamemodeHitMods(
    HitMods::FromNames({ { "heavySetIncomingMult", 0.9 } }));
  REQUIRE(t.Blow(blow) == Catch::Approx(helmet));
}

TEST_CASE("THORNSWOOD: Riposte multiplies the first blow soon after a block",
          "[HitMods][TES5DamageFormula]")
{
  ModsPair t(GetPartOne());
  ModsPair::Wear(*t.attacker, { ModsWorn(kModsIronDagger) });
  const auto blow = ModsPair::Hit(kModsIronDagger);
  const float plain = t.Blow(blow);

  t.attacker->SetGamemodeHitMods(HitMods::FromNames(
    { { "afterBlockMult", 1.3 }, { "afterBlockSeconds", 2 } }));
  // No block yet.
  REQUIRE(t.Blow(blow) == Catch::Approx(plain));

  t.attacker->SetLastBlockedHitAt(t.time);
  t.time += 1s;
  REQUIRE(t.Blow(blow) == Catch::Approx(plain * 1.3f));
  t.time += 2s;
  REQUIRE(t.Blow(blow) == Catch::Approx(plain));

  // Without the perk a block changes nothing.
  t.attacker->SetLastBlockedHitAt(t.time);
  t.attacker->SetGamemodeHitMods({});
  REQUIRE(t.Blow(blow) == Catch::Approx(plain));
  t.attacker->SetLastBlockedHitAt(std::nullopt);
}

TEST_CASE("THORNSWOOD: the tree's per-point values change a blow",
          "[HitMods][ActorCombatValues][TES5DamageFormula]")
{
  ModsPair t(GetPartOne());
  ModsPair::Wear(*t.attacker, { ModsWorn(kModsIronSword) });
  auto blow = ModsPair::Hit(kModsIronSword);
  const float plain = t.Blow(blow);

  // One-Handed, ten points of 5: OneHandedMod 50, the hidden skill boost
  // perk's half again, on a sword.
  t.attacker->SetGamemodeValueAdds(
    ActorCombatValues::AddsFromNames({ { "OneHandedMod", 50 } }));
  REQUIRE(t.Blow(blow) == Catch::Approx(plain * 1.5f));
  t.attacker->SetGamemodeValueAdds({});

  // And on a dagger: Skyrim.esm's skill boost entry names no dagger, and the
  // server adds it (PerkEntryPoints, WithDagger; Patrick's A on 22 Dec).
  ModsPair::Wear(*t.attacker, { ModsWorn(kModsIronDagger) });
  const auto stab = ModsPair::Hit(kModsIronDagger);
  const float plainStab = t.Blow(stab);
  t.attacker->SetGamemodeValueAdds(
    ActorCombatValues::AddsFromNames({ { "OneHandedMod", 50 } }));
  REQUIRE(t.Blow(stab) == Catch::Approx(plainStab * 1.5f));
  t.attacker->SetGamemodeValueAdds({});

  // Block: more of a blocked blow is taken. The hidden perk counts BlockMod
  // only while the target holds its block (IsBlocking), as a blocked blow
  // lands in the game.
  ModsPair::Wear(*t.attacker, { ModsWorn(kModsIronSword) });
  blow.isHitBlocked = true;
  t.target->SetIsBlockActive(true);
  const float blocked = t.Blow(blow);
  t.target->SetGamemodeValueAdds(
    ActorCombatValues::AddsFromNames({ { "BlockMod", 50 } }));
  REQUIRE(t.Blow(blow) < blocked);
  t.target->SetGamemodeValueAdds({});
  t.target->SetIsBlockActive(false);
}

TEST_CASE("THORNSWOOD: a sword strikes critical hits more often, and a mace, "
          "a hammer and an arrow count less of the armour",
          "[HitMods][TES5DamageFormula]")
{
  constexpr uint32_t kIronMace = 0x13982, kIronWarhammer = 0x13981,
                     kIronBattleaxe = 0x13980, kIronGreatsword = 0x1359d;
  ModsPair t(GetPartOne());
  const auto add = [&](uint32_t weapon, uint32_t roll) {
    ModsPair::Wear(*t.attacker, { ModsWorn(weapon) });
    const auto hit = ModsPair::Hit(weapon);
    return TES5DamageFormula([roll] { return roll; })
             .CalculateDamage(*t.attacker, *t.target, hit) -
      t.Blow(hit);
  };
  REQUIRE(add(kModsIronSword, 0) == 0.f);
  t.attacker->SetGamemodeHitMods(
    HitMods::FromNames({ { "swordCriticalChance", 20 } }));
  REQUIRE(add(kModsIronSword, 199) > 0.f);
  REQUIRE(add(kModsIronSword, 200) == 0.f);
  REQUIRE(add(kIronGreatsword, 199) > 0.f);
  REQUIRE(add(kIronMace, 0) == 0.f);
  REQUIRE(add(kModsIronDagger, 0) == 0.f);

  // An iron cuirass on a person: 25 x the Nord's 1.06, rounded up 27, at
  // 0.12% x 3.6, and 3% for the piece.
  const float cut = 27.f * 0.0012f * 3.6f + 0.03f;
  const auto through = [&](uint32_t weapon) {
    ModsPair::Wear(*t.attacker, { ModsWorn(weapon) });
    const auto hit = ModsPair::Hit(weapon);
    ModsPair::Wear(*t.target, {});
    const float bare = t.Blow(hit);
    ModsPair::Wear(*t.target, { ModsWorn(kModsIronCuirass) });
    return t.Blow(hit) / bare;
  };
  t.attacker->SetGamemodeHitMods({});
  REQUIRE(through(kIronMace) == Catch::Approx(1.f - cut));
  t.attacker->SetGamemodeHitMods(HitMods::FromNames(
    { { "bluntArmourMult", 0.75 }, { "bowArmourMult", 0.5 } }));
  REQUIRE(through(kIronMace) == Catch::Approx(1.f - cut * 0.75f));
  REQUIRE(through(kIronWarhammer) == Catch::Approx(1.f - cut * 0.75f));
  REQUIRE(through(kModsHuntingBow) == Catch::Approx(1.f - cut * 0.5f));
  // The other weapons meet all of it, a battleaxe too.
  REQUIRE(through(kIronBattleaxe) == Catch::Approx(1.f - cut));
  REQUIRE(through(kModsIronSword) == Catch::Approx(1.f - cut));
}

TEST_CASE("THORNSWOOD: a block is just raised for a third of a second, and "
          "not when it was up a moment before",
          "[HitMods]")
{
  ModsPair t(GetPartOne());
  REQUIRE(!t.target->IsBlockJustRaised());
  t.target->SetIsBlockActive(true);
  REQUIRE(t.target->IsBlockJustRaised());
  t.time += 300ms;
  // Said again while it is up: the block is no newer for it.
  t.target->SetIsBlockActive(true);
  REQUIRE(t.target->IsBlockJustRaised());
  t.time += 50ms;
  REQUIRE(!t.target->IsBlockJustRaised());
  // Tapped again at once.
  t.target->SetIsBlockActive(false);
  t.time += 500ms;
  t.target->SetIsBlockActive(true);
  REQUIRE(!t.target->IsBlockJustRaised());
  // After a second's rest.
  t.target->SetIsBlockActive(false);
  t.time += 1000ms;
  t.target->SetIsBlockActive(true);
  REQUIRE(t.target->IsBlockJustRaised());
  t.target->SetIsBlockActive(false);
}
