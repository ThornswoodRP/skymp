// THORNSWOOD PATCH (Thornswood #8416). The server works out every weapon and
// spell hit, and it read no value of the attacker or the target, so the skill
// tree, drunk Resist and Fortify potions, a race's resistance and a ring of
// resistance changed no hit. ActorCombatValues reads them the way the game's
// own damage does; these check each source and what it does to a hit.
#include "TestUtils.hpp"
#include <catch2/catch_all.hpp>

#include "ActorCombatValues.h"
#include "HitData.h"
#include "PerkEntryPoints.h"
#include "SpellCastData.h"
#include "formulas/TES5DamageFormula.h"

#include <algorithm>
#include <chrono>
#include <memory>
#include <stdexcept>
#include <vector>

PartOne& GetPartOne();

namespace {
using namespace std::chrono_literals;

constexpr uint32_t kIronDagger = 0x1397e;     // 4 damage, one-handed
constexpr uint32_t kFlames = 0x12fcd;         // Fire Damage 8, Destruction
constexpr uint32_t kDarkElfRace = 0x13742;    // RaceDarkElf: FireResist 50
constexpr uint32_t kBretonRace = 0x13741;     // RaceBreton: MagicResist 25
constexpr uint32_t kAlchResistFire = 0x3eaea; // Peak, FireResist
constexpr uint32_t kAlchFortifyOneHanded = 0x3eb19; // Peak, OneHandedPowerMod
constexpr uint32_t kIronGreatsword = 0x1359d;       // 15 damage, two-handed
constexpr uint32_t kIronSword = 0x12eb7;            // 7 damage, one-handed

// Thornswood #8432. NPC records, each holding one perk that changes a blow:
// crNerfDamage05 (a blow x 0.5), crExtraDamage02 (x 1.5 with a two-handed
// weapon, x 2 otherwise) and crDragonResistNPCs (x 0.5 on what lands from
// anybody without the PlayerKeyword). The bandits are Nords and no template
// gives them stats or perks. EncBandit01TemplateMelee is One-Handed 20 and
// Two-Handed 25; Dragonborn.esm, which the tests load, makes
// EncBandit04TemplateMelee One-Handed 48 and Two-Handed 53.
constexpr uint32_t kEncBandit01TemplateMelee = 0x39cfd;
constexpr uint32_t kEncBandit04TemplateMelee = 0x1e60d;
constexpr uint32_t kEncDragon01Fire = 0x1ca03;

// A blow with a one-handed weapon by a Nord person: One-Handed 20, so
// 1 + 20 / 200 (fDamagePCSkillMax 1.5).
constexpr float kNordOneHandedMult = 1.1f;

// Thornswood #9063: what lands on a person is multiplied by the difficulty,
// Expert's fDiffMultHPToPCH 1.5 from an NPC and fDiffMultHPByPCH 0.75 from
// another person, a blow and a spell alike. The Pair's target
// is a person; Blow and Flames give what lands without it, so the checks
// read the parts they are about.
constexpr float kLandsOnPersonAtExpert = 1.5f;
constexpr float kBetweenPeopleAtExpert = 0.75f;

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
    for (const uint32_t npc : npcs) {
      p.DestroyActor(npc);
    }
    p.DestroyActor(0xff000000);
    p.DestroyActor(0xff000001);
    DoDisconnect(p, 0);
    p.worldState.SetTimerClock({});
  }

  float Blow(uint32_t weapon = kIronDagger)
  {
    HitData hitData;
    hitData.source = weapon;
    return DamageFormulaWithoutCriticals().CalculateDamage(*attacker, *target,
                                                           hitData) /
      kBetweenPeopleAtExpert;
  }

  // An NPC of the base record given, at formId; the Pair takes it away.
  MpActor& Npc(uint32_t formId, uint32_t baseId)
  {
    p.worldState.AddForm(
      std::make_unique<MpActor>(
        LocationalData{ { 0, 0, 0 },
                        { 0, 0, 0 },
                        FormDesc::FromFormId(0x3c, p.worldState.espmFiles) },
        p.CreateFormCallbacks(), baseId),
      formId);
    npcs.push_back(formId);
    auto& npc = p.worldState.GetFormAt<MpActor>(formId);
    npc.SetEquipment(Equipment());
    return npc;
  }

  float Flames()
  {
    SpellCastData cast;
    cast.spell = kFlames;
    return DamageFormulaWithoutCriticals().CalculateDamage(*attacker, *target,
                                                           cast) /
      kBetweenPeopleAtExpert;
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
  std::vector<uint32_t> npcs;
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
  REQUIRE(t.Blow() == Catch::Approx(4.f * kNordOneHandedMult));

  // Might, five points: attackDamageMult +0.25.
  t.attacker->SetGamemodeValueAdds(
    ActorCombatValues::AddsFromNames({ { "attackDamageMult", 0.25 } }));
  REQUIRE(t.Blow() == Catch::Approx(5.f * kNordOneHandedMult));

  // Resilience, ten points: damageResist +100, 12% off at the game's 0.12.
  t.target->SetGamemodeValueAdds(
    ActorCombatValues::AddsFromNames({ { "damageResist", 100 } }));
  REQUIRE(t.Blow() == Catch::Approx(5.f * kNordOneHandedMult * 0.88f));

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
  // The hidden AlchemySkillBoosts perk: 1 + 20 / 100, on a mace, a sword or
  // a war axe, and on a dagger too: Skyrim.esm's entry names no dagger, and
  // the server adds it (Thornswood #9823, PerkEntryPoints WithDagger).
  REQUIRE(t.Blow(kIronSword) ==
          Catch::Approx(7.f * kNordOneHandedMult * 1.2f));
  REQUIRE(t.Blow() == Catch::Approx(4.f * kNordOneHandedMult * 1.2f));

  t.Drink(*t.target, kAlchResistFire, 40.f, 60);
  REQUIRE(t.Flames() == Catch::Approx(8.f * 0.6f));
  // A second of the same potion takes the first one's place.
  t.Wait(30s);
  t.Drink(*t.target, kAlchResistFire, 40.f, 60);
  REQUIRE(t.Flames() == Catch::Approx(8.f * 0.6f));

  t.Wait(31s); // the Fortify One-Handed has run out, the second Resist not
  REQUIRE(t.Blow(kIronSword) == Catch::Approx(7.f * kNordOneHandedMult));
  REQUIRE(t.Flames() == Catch::Approx(8.f * 0.6f));
  t.Wait(30s);
  REQUIRE(t.Flames() == Catch::Approx(8.f));
  REQUIRE(t.target->GetHeldValueDelta(espm::ActorValue::FireResist) == 0.f);
}

TEST_CASE("A blow is multiplied by its weapon skill",
          "[ActorCombatValues][TES5DamageFormula]")
{
  Pair t(GetPartOne());
  // A Nord person, the Player record's race: One-Handed 20, Two-Handed 25.
  REQUIRE(ActorCombatValues::Get(*t.attacker, espm::ActorValue::OneHanded) ==
          20.f);
  REQUIRE(t.Blow() == Catch::Approx(4.f * 1.1f));
  REQUIRE(t.Blow(kIronGreatsword) == Catch::Approx(15.f * 1.125f));

  // A Breton person: the Nord's 5 in One-Handed and 10 in Two-Handed are
  // not theirs.
  t.Race(*t.attacker, kBretonRace);
  REQUIRE(ActorCombatValues::Get(*t.attacker, espm::ActorValue::OneHanded) ==
          15.f);
  REQUIRE(t.Blow() == Catch::Approx(4.f * 1.075f));
  REQUIRE(t.Blow(kIronGreatsword) == Catch::Approx(15.f * 1.075f));

  // What the gamemode adds to a skill counts.
  t.attacker->SetGamemodeValueAdds(
    ActorCombatValues::AddsFromNames({ { "OneHanded", 30 } }));
  REQUIRE(t.Blow() == Catch::Approx(4.f * 1.225f));

  // An NPC's skill goes from 1 to 3 (fDamageSkillMax), and its perks count:
  // EncBandit01TemplateMelee, One-Handed 20, crNerfDamage05.
  auto& bandit = t.Npc(0xff000010, kEncBandit01TemplateMelee);
  REQUIRE(!bandit.IsCreatedAsPlayer());
  REQUIRE(ActorCombatValues::Get(bandit, espm::ActorValue::OneHanded) == 20.f);
  HitData hitData;
  hitData.source = kIronDagger;
  REQUIRE(DamageFormulaWithoutCriticals().CalculateDamage(bandit, *t.target,
                                                          hitData) ==
          Catch::Approx(4.f * 1.4f * 0.5f * kLandsOnPersonAtExpert));
}

TEST_CASE("The perks an NPC holds change its blows and what lands on it",
          "[ActorCombatValues][TES5DamageFormula]")
{
  Pair t(GetPartOne());
  // crExtraDamage02: x 1.5 with a two-handed weapon, x 2 with any other.
  // One-Handed 48 is 1 + 2 x 0.48, Two-Handed 53 is 1 + 2 x 0.53.
  auto& bandit = t.Npc(0xff000010, kEncBandit04TemplateMelee);
  HitData hitData;
  hitData.source = kIronDagger;
  REQUIRE(DamageFormulaWithoutCriticals().CalculateDamage(bandit, *t.target,
                                                          hitData) ==
          Catch::Approx(4.f * 1.96f * 2.f * kLandsOnPersonAtExpert));
  hitData.source = kIronGreatsword;
  REQUIRE(DamageFormulaWithoutCriticals().CalculateDamage(bandit, *t.target,
                                                          hitData) ==
          Catch::Approx(15.f * 2.06f * 1.5f * kLandsOnPersonAtExpert));

  // crDragonResistNPCs: what lands on the dragon from an NPC is halved, from
  // a person (the PlayerKeyword) not.
  auto& dragon = t.Npc(0xff000011, kEncDragon01Fire);
  using PerkEntryPoints::EntryPoint;
  using PerkEntryPoints::Subject;
  REQUIRE(PerkEntryPoints::Apply(EntryPoint::kModIncomingDamage, dragon,
                                 { Subject::Actor(dragon),
                                   Subject::Actor(*t.attacker),
                                   Subject::Weapon(kIronDagger) },
                                 10.f) == 10.f);
  REQUIRE(
    PerkEntryPoints::Apply(EntryPoint::kModIncomingDamage, dragon,
                           { Subject::Actor(dragon), Subject::Actor(bandit),
                             Subject::Weapon(kIronDagger) },
                           10.f) == 5.f);

  // A person holds the Player record's perks, the two hidden ones among them.
  const auto perks = PerkEntryPoints::PerksOf(*t.attacker);
  REQUIRE(perks.size() == 12);
  REQUIRE(std::count_if(perks.begin(), perks.end(), [](const auto& perk) {
            return perk.first == 0xcf788 || perk.first == 0xa725c;
          }) == 2);
}
