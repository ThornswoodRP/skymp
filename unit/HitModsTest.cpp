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
#include "PerkEntryPoints.h"
#include "formulas/TES5DamageFormula.h"

#include <chrono>
#include <spdlog/spdlog.h>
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
    return TES5DamageFormula{}.CalculateDamage(*attacker, *target, hit);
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
  REQUIRE(HitMods::Names().size() == 6);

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

  // Skyrim.esm's skill boost entry names no dagger (as the Fortify
  // One-Handed potion's, ActorCombatValuesTest), so a dagger gains nothing,
  // as in the game. Measured on this pull request's first build.
  ModsPair::Wear(*t.attacker, { ModsWorn(kModsIronDagger) });
  const auto stab = ModsPair::Hit(kModsIronDagger);
  const float plainStab = t.Blow(stab);
  t.attacker->SetGamemodeValueAdds(
    ActorCombatValues::AddsFromNames({ { "OneHandedMod", 50 } }));
  REQUIRE(t.Blow(stab) == Catch::Approx(plainStab));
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

// MEASUREMENT (Thornswood #9823, Patrick's A on 22 Dec: daggers count). What
// the two hidden perks every person holds ask before a One-Handed Mod or
// PowerMod counts, printed into the log so the dagger's place in them can be
// written from the record itself. Holds nothing yet; the change replaces it.
TEST_CASE("THORNSWOOD: the hidden perks' One-Handed entries, measured",
          "[HitMods][PerkEntryPoints]")
{
  auto& p = GetPartOne();
  auto& browser = p.worldState.GetEspm().GetBrowser();
  auto& cache = p.worldState.GetEspmCache();
  for (uint32_t perkId : { 0xcf788u, 0xa725cu }) {
    const auto perk = browser.LookupById(perkId);
    const auto record = espm::Convert<espm::PERK>(perk.rec);
    REQUIRE(record);
    const auto data = record->GetData(cache);
    size_t i = 0;
    for (const auto& effect : data.entryPoints) {
      ++i;
      if (effect.dataType != 2 || effect.values.empty()) {
        continue;
      }
      const auto av =
        static_cast<espm::ActorValue>(static_cast<int32_t>(effect.values[0]));
      if (av != espm::ActorValue::OneHandedMod &&
          av != espm::ActorValue::OneHandedPowerMod) {
        continue;
      }
      spdlog::warn("MEASURE9823 perk {:#x} entry {} point {} function {} "
                   "rank {} priority {} av {} mult {}",
                   perkId, i, effect.entryPoint, effect.function, effect.rank,
                   effect.priority, effect.values[0],
                   effect.values.size() > 1 ? effect.values[1] : 0.f);
      for (size_t t = 0; t < effect.tabs.size(); ++t) {
        for (const auto& c : effect.tabs[t]) {
          const auto d = c.ctda.GetDefaultData();
          const uint16_t fn = c.ctda.functionIndex;
          const int runOn = static_cast<int>(c.ctda.runOnType);
          const float compare = c.ctda.comparisonValue;
          const uint32_t p1 = d.firstParameter, p2 = d.secondParameter;
          spdlog::warn("MEASURE9823   tab {} function {} runOn {} param1 "
                       "{:#x} (global {:#x}) param2 {:#x} op {} flags {} "
                       "compare {}",
                       t, fn, runOn, p1, perk.ToGlobalId(p1), p2,
                       static_cast<int>(c.ctda.GetOperator()),
                       static_cast<int>(c.ctda.GetFlags()), compare);
        }
      }
    }
  }
}
