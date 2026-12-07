// THORNSWOOD PATCH (Thornswood #8416). The server works out every weapon and
// spell hit, and it read no value of the attacker or the target, so the skill
// tree, drunk Resist and Fortify potions, a race's resistance and a ring of
// resistance changed no hit. ActorCombatValues reads them the way the game's
// own damage does; these check each source and what it does to a hit.
#include "TestUtils.hpp"
#include <catch2/catch_all.hpp>

#include "ActorCombatValues.h"
#include "HitData.h"
#include "SpellCastData.h"
#include "formulas/TES5DamageFormula.h"

#include <chrono>
#include <stdexcept>

PartOne& GetPartOne();

namespace {
using namespace std::chrono_literals;

constexpr uint32_t kIronDagger = 0x1397e;     // 4 damage, one-handed
constexpr uint32_t kFlames = 0x12fcd;         // Fire Damage 8, Destruction
constexpr uint32_t kDarkElfRace = 0x13742;    // RaceDarkElf: FireResist 50
constexpr uint32_t kBretonRace = 0x13741;     // RaceBreton: MagicResist 25
constexpr uint32_t kAlchResistFire = 0x3eaea; // Peak, FireResist
constexpr uint32_t kAlchFortifyOneHanded = 0x3eb19; // Peak, OneHandedPowerMod

struct Pair
{
  explicit Pair(PartOne& p_)
    : p(p_)
  {
    p.worldState.SetTimerClock([this] { return time; });
    DoConnect(p, 0);
    p.CreateActor(0xff000000, { 0, 0, 0 }, 0, 0x3c);
    p.SetUserActor(0, 0xff000000);
    p.CreateActor(0xff000001, { 0, 0, 0 }, 0, 0x3c);
    attacker = &p.worldState.GetFormAt<MpActor>(0xff000000);
    target = &p.worldState.GetFormAt<MpActor>(0xff000001);
    attacker->SetEquipment(Equipment());
    target->SetEquipment(Equipment());
  }

  ~Pair()
  {
    p.DestroyActor(0xff000000);
    p.DestroyActor(0xff000001);
    DoDisconnect(p, 0);
    p.worldState.SetTimerClock({});
  }

  float Blow()
  {
    HitData hitData;
    hitData.source = kIronDagger;
    return TES5DamageFormula{}.CalculateDamage(*attacker, *target, hitData);
  }

  float Flames()
  {
    SpellCastData cast;
    cast.spell = kFlames;
    return TES5DamageFormula{}.CalculateDamage(*attacker, *target, cast);
  }

  void Race(MpActor& actor, uint32_t raceId)
  {
    Appearance appearance;
    appearance.raceId = raceId;
    actor.SetAppearance(&appearance);
  }

  void Drink(MpActor& actor, uint32_t effectId, float magnitude,
             uint32_t duration)
  {
    std::vector<espm::Effects::Effect> effects(1);
    effects[0].effectId = effectId;
    effects[0].magnitude = magnitude;
    effects[0].duration = duration;
    actor.ApplyMagicEffects(effects);
  }

  void Wait(std::chrono::seconds seconds)
  {
    time += seconds;
    p.worldState.Tick();
  }

  PartOne& p;
  std::chrono::system_clock::time_point time =
    std::chrono::system_clock::now();
  MpActor* attacker = nullptr;
  MpActor* target = nullptr;
};
}

TEST_CASE("Value names read back as the engine spells them",
          "[ActorCombatValues]")
{
  using espm::ActorValue;
  REQUIRE(ActorCombatValues::FromName("attackDamageMult") ==
          ActorValue::AttackDamageMult);
  REQUIRE(ActorCombatValues::FromName("damageResist") ==
          ActorValue::DamageResist);
  REQUIRE(ActorCombatValues::FromName("DestructionPowerMod") ==
          ActorValue::DestructionPowerMod);
  REQUIRE(ActorCombatValues::FromName("magicResist") ==
          ActorValue::MagicResist);
  REQUIRE(ActorCombatValues::FromName("healRateMult") ==
          ActorValue::HealRateMult_or_CombatHealthRegenMultMod);
  REQUIRE(ActorCombatValues::FromName("ReflectDamage") ==
          ActorValue::ReflectDamage);
  REQUIRE(!ActorCombatValues::FromName("spellPowerMult"));
  REQUIRE(!ActorCombatValues::FromName("None"));
  for (int32_t i = 0; i <= static_cast<int32_t>(ActorValue::ReflectDamage);
       ++i) {
    const auto av = static_cast<ActorValue>(i);
    REQUIRE(ActorCombatValues::FromName(ActorCombatValues::NameOf(av)) == av);
  }

  const auto adds =
    ActorCombatValues::AddsFromNames({ { "attackDamageMult", 0.25 },
                                       { "health", 0 },
                                       { "damageResist", 10 },
                                       { "DamageResist", 5 } });
  REQUIRE(adds.size() == 2);
  REQUIRE(adds.at(ActorValue::AttackDamageMult) == 0.25f);
  REQUIRE(adds.at(ActorValue::DamageResist) == 15.f);
  REQUIRE_THROWS_AS(
    ActorCombatValues::AddsFromNames({ { "spellPowerMult", 5 } }),
    std::runtime_error);
}

TEST_CASE("The skill tree's Might and Resilience change a blow",
          "[ActorCombatValues][TES5DamageFormula]")
{
  Pair t(GetPartOne());
  REQUIRE(t.Blow() == 4.f);

  // Might, five points: attackDamageMult +0.25.
  t.attacker->SetGamemodeValueAdds(
    ActorCombatValues::AddsFromNames({ { "attackDamageMult", 0.25 } }));
  REQUIRE(t.Blow() == Catch::Approx(5.f));

  // Resilience, ten points: damageResist +100, 12% off at the game's 0.12.
  t.target->SetGamemodeValueAdds(
    ActorCombatValues::AddsFromNames({ { "damageResist", 100 } }));
  REQUIRE(t.Blow() == Catch::Approx(5.f * 0.88f));

  // Penalties below the start never make a blow heal.
  t.attacker->SetGamemodeValueAdds(
    ActorCombatValues::AddsFromNames({ { "attackDamageMult", -2 } }));
  REQUIRE(t.Blow() == 0.f);
}

TEST_CASE("A race's resistance and Ward take a spell's damage down",
          "[ActorCombatValues][TES5DamageFormula]")
{
  Pair t(GetPartOne());
  // Nord target: frost resistance only, so Flames lands whole.
  REQUIRE(t.Flames() == Catch::Approx(8.f));

  t.Race(*t.target, kDarkElfRace); // FireResist 50
  REQUIRE(t.Flames() == Catch::Approx(4.f));

  // Ward: magicResist, then the fire resistance.
  t.target->SetGamemodeValueAdds(
    ActorCombatValues::AddsFromNames({ { "magicResist", 10 } }));
  REQUIRE(t.Flames() == Catch::Approx(8.f * 0.9f * 0.5f));

  // Potency in Destruction: the caster's DestructionPowerMod.
  t.attacker->SetGamemodeValueAdds(
    ActorCombatValues::AddsFromNames({ { "DestructionPowerMod", 50 } }));
  REQUIRE(t.Flames() == Catch::Approx(8.f * 1.5f * 0.9f * 0.5f));

  // A person's resistance stops at the game's 85.
  t.Race(*t.target, kBretonRace); // MagicResist 25
  t.target->SetGamemodeValueAdds(
    ActorCombatValues::AddsFromNames({ { "magicResist", 100 } }));
  REQUIRE(t.Flames() == Catch::Approx(8.f * 1.5f * 0.15f));
}

TEST_CASE("A drunk Resist or Fortify potion holds for its duration",
          "[ActorCombatValues][TES5DamageFormula]")
{
  Pair t(GetPartOne());
  t.Drink(*t.attacker, kAlchFortifyOneHanded, 20.f, 60);
  REQUIRE(t.attacker->GetHeldValueDelta(espm::ActorValue::OneHandedPowerMod) ==
          20.f);
  REQUIRE(t.Blow() == Catch::Approx(4.8f));

  t.Drink(*t.target, kAlchResistFire, 40.f, 60);
  REQUIRE(t.Flames() == Catch::Approx(8.f * 0.6f));
  // A second of the same potion takes the first one's place.
  t.Wait(30s);
  t.Drink(*t.target, kAlchResistFire, 40.f, 60);
  REQUIRE(t.Flames() == Catch::Approx(8.f * 0.6f));

  t.Wait(31s); // the Fortify One-Handed has run out, the second Resist not
  REQUIRE(t.Blow() == 4.f);
  REQUIRE(t.Flames() == Catch::Approx(8.f * 0.6f));
  t.Wait(30s);
  REQUIRE(t.Flames() == Catch::Approx(8.f));
  REQUIRE(t.target->GetHeldValueDelta(espm::ActorValue::FireResist) == 0.f);
}
