#include "HitData.h"
#include "PerkEntryPoints.h"
#include "ScriptedCast.h"
#include "SpellCastData.h"
#include "TestUtils.hpp"
#include "formulas/TES5DamageFormula.h"
#include "libespm/espm.h"

PartOne& GetPartOne();

/*
  Thornswood #10494. A person who rose as undead (MpActor::SetRisen) counts as
  undead, and harms nothing undead while everything else is as before.
*/
namespace {
constexpr uint32_t kTheRisen = 0xff000300;
constexpr uint32_t kRisensOther = 0xff000301;
constexpr uint32_t kRisensDraugr = 0x1006ac;
constexpr uint32_t kRisensHulda = 0x1a66e;
constexpr uint32_t kRisensDagger = 0x1397e;
constexpr uint32_t kRisensFlames = 0x12fcd;
constexpr uint32_t kRisensActorTypeUndead = 0x13796;

struct RisenFixture
{
  PartOne& p = GetPartOne();

  RisenFixture()
  {
    p.worldState.npcEnabled = true;
    p.worldState.npcAllowEssential = true;
    p.worldState.npcAllowCrimeFaction = true;
    p.worldState.npcSettings["Skyrim.esm"].spawnInInterior = true;
    p.SetDamageFormula(
      std::make_unique<TES5DamageFormula>(DamageFormulaWithoutCriticals()));
    p.CreateActor(kTheRisen, { 0, 0, 0 }, 0, 0x3c);
    p.CreateActor(kRisensOther, { 0, 40, 0 }, 180, 0x3c);
  }
  MpActor& At(uint32_t id) { return p.worldState.GetFormAt<MpActor>(id); }
  float Blow(uint32_t from, uint32_t to)
  {
    HitData hit;
    hit.aggressor = from;
    hit.target = to;
    hit.source = kRisensDagger;
    return p.CalculateDamage(At(from), At(to), hit);
  }
  float Spell(uint32_t from, uint32_t to)
  {
    SpellCastData cast;
    cast.caster = from;
    cast.target = to;
    cast.spell = kRisensFlames;
    return p.CalculateDamage(At(from), At(to), cast);
  }
};
}

TEST_CASE("Somebody who rose counts as undead until it is taken off",
          "[Risen][espm]")
{
  RisenFixture f;
  REQUIRE_FALSE(f.At(kTheRisen).IsRisen());
  REQUIRE_FALSE(PerkEntryPoints::HasKeyword(f.At(kTheRisen), kRisensActorTypeUndead));
  f.At(kTheRisen).SetRisen(true);
  REQUIRE(f.At(kTheRisen).IsRisen());
  REQUIRE(PerkEntryPoints::HasKeyword(f.At(kTheRisen), kRisensActorTypeUndead));
  REQUIRE(f.At(kTheRisen).GetDynamicFields().GetValueDump("_skympRisen") ==
          "true");
  f.At(kTheRisen).SetRisen(false);
  REQUIRE_FALSE(f.At(kTheRisen).IsRisen());
  REQUIRE_FALSE(PerkEntryPoints::HasKeyword(f.At(kTheRisen), kRisensActorTypeUndead));
}

TEST_CASE("Somebody who rose harms no undead by weapon or spell, and is harmed "
          "by them as before",
          "[Risen][espm]")
{
  RisenFixture f;
  const float blow = f.Blow(kTheRisen, kRisensDraugr), spell = f.Spell(kTheRisen, kRisensDraugr);
  const float struck = f.Blow(kRisensDraugr, kTheRisen);
  REQUIRE(blow > 0.f);
  REQUIRE(spell > 0.f);
  f.At(kTheRisen).SetRisen(true);

  REQUIRE(f.Blow(kTheRisen, kRisensDraugr) == 0.f);
  REQUIRE(f.Spell(kTheRisen, kRisensDraugr) == 0.f);
  REQUIRE(f.Blow(kRisensDraugr, kTheRisen) == struck);
  REQUIRE(f.Blow(kTheRisen, kRisensHulda) > 0.f);
  REQUIRE(f.Blow(kTheRisen, kRisensOther) > 0.f);
  REQUIRE(f.Blow(kRisensOther, kTheRisen) > 0.f);

  // Two who rose do nothing to each other.
  f.At(kRisensOther).SetRisen(true);
  REQUIRE(f.Blow(kTheRisen, kRisensOther) == 0.f);
  REQUIRE(f.Blow(kRisensOther, kTheRisen) == 0.f);

  f.At(kRisensOther).SetRisen(false);
  f.At(kTheRisen).SetRisen(false);
  REQUIRE(f.Blow(kTheRisen, kRisensDraugr) == blow);
}

TEST_CASE("A poison laid by somebody who rose does nothing to undead",
          "[Risen][espm]")
{
  RisenFixture f;
  auto& browser = f.p.GetEspm().GetBrowser();
  // CW01BWraithPoison: Damage Health, 50 at once.
  const auto poison = browser.LookupById(0xe2d3d);
  REQUIRE(poison.rec);
  const auto potion = espm::Convert<espm::ALCH>(poison.rec);
  REQUIRE(potion);
  auto effects =
    potion->GetData(f.p.worldState.GetEspmCache()).effects;
  REQUIRE_FALSE(effects.empty());
  for (auto& effect : effects) {
    effect.effectId = poison.ToGlobalId(effect.effectId);
    effect.duration = 0;
  }
  auto& draugr = f.At(kRisensDraugr);
  draugr.SetIsDead(false);
  draugr.SetPercentages({ 1, 1, 1 });
  f.At(kTheRisen).SetRisen(true);
  for (auto effect : effects)
    draugr.ApplyMagicEffect(effect, false, false, kTheRisen);
  REQUIRE(draugr.GetChangeForm().actorValues.healthPercentage == 1.f);

  f.At(kTheRisen).SetRisen(false);
  for (auto effect : effects)
    draugr.ApplyMagicEffect(effect, false, false, kTheRisen);
  REQUIRE(draugr.GetChangeForm().actorValues.healthPercentage < 1.f);
  draugr.SetPercentages({ 1, 1, 1 });
}

TEST_CASE("Healing takes health from somebody who rose", "[Risen][espm]")
{
  RisenFixture f;
  auto& actor = f.At(kTheRisen);
  const float most = actor.GetMaximumValues().health;
  REQUIRE(most > 0.f);
  actor.SetPercentages({ 0.5f, 0.5f, 0.5f });
  actor.RestoreActorValue(espm::ActorValue::Health, most * 0.2f);
  REQUIRE_THAT(actor.GetChangeForm().actorValues.healthPercentage,
               Catch::Matchers::WithinAbs(0.7, 0.001));
  actor.SetRisen(true);
  actor.RestoreActorValue(espm::ActorValue::Health, most * 0.2f);
  REQUIRE_THAT(actor.GetChangeForm().actorValues.healthPercentage,
               Catch::Matchers::WithinAbs(0.5, 0.001));
  actor.RestoreActorValue(espm::ActorValue::Magicka,
                          actor.GetMaximumValues().magicka * 0.2f);
  REQUIRE_THAT(actor.GetChangeForm().actorValues.magickaPercentage,
               Catch::Matchers::WithinAbs(0.7, 0.001));
}
