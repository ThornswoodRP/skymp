#include "TES5DamageFormula.h"

#include "ActorCombatValues.h"
#include "HitData.h"
#include "HitMods.h"
#include "MpActor.h"
#include "PerkEntryPoints.h"
#include "SpellCastData.h"
#include "WorldState.h"
#include "libespm/espm.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <fmt/format.h>
#include <optional>
#include <random>
#include <spdlog/spdlog.h>
#include <stdexcept>
#include <string>
#include <utility>

namespace internal {

bool IsUnarmedAttack(const uint32_t sourceFormId)
{
  return sourceFormId == 0x1f4;
}

/*
  THORNSWOOD (the Server Mechanics package's item damage panel). A weapon's
  base damage is its record's, unless the gamemode set another for that
  weapon (WorldState::equipmentBaseOverrides, ScampServer's
  setEquipmentBaseOverrides). Every place the formula reads a weapon's
  damage reads it here, so a hit, a bash and a block all see the same
  number.
*/
float WeaponBaseDamageOf(const WorldState& world, uint32_t weaponId,
                         const espm::WEAP::Data& data)
{
  if (const auto value = world.equipmentBaseOverrides.WeaponDamage(weaponId)) {
    return *value;
  }
  return data.weapData ? static_cast<float>(data.weapData->damage) : 0.f;
}

/*
  THORNSWOOD (the package's spell damage panel and its damage over time
  fix). The effects of a spell that take health from its target, each with
  its base damage: the magnitude, and for a spell that is not a
  concentration spell the magnitude times its duration in seconds. A
  fire-and-forget spell's damage effect is damage per second, and the
  client reports its hit once, so the whole of it is counted at that hit;
  a concentration spell keeps arriving as hits, a second at a time.
  The panel's number for a spell is the sum of these, and an override
  scales each one by the override over that sum, so perks and resistances
  still apply to each effect as before.
*/
struct SpellDamageEffect
{
  uint32_t effectId = 0;
  float base = 0.f;
  espm::ActorValue resistValue = espm::ActorValue::None;
};

// None for an effect that takes no health.
std::optional<SpellDamageEffect> DamageEffectOf(WorldState& world,
                                                uint32_t effectId,
                                                float magnitude,
                                                uint32_t duration,
                                                bool concentration)
{
  const auto magicEffect = espm::GetData<espm::MGEF>(effectId, &world);
  const bool harmful =
    magicEffect.data.IsFlagSet(espm::MGEF::Flags::Hostile) ||
    magicEffect.data.IsFlagSet(espm::MGEF::Flags::Detrimental);
  if (!harmful ||
      magicEffect.data.effectType == espm::MGEF::EffectType::Paralysis ||
      magicEffect.data.primaryAV != espm::ActorValue::Health) {
    return std::nullopt;
  }
  float base = magnitude;
  if (!concentration) {
    base *= static_cast<float>(std::max(duration, 1u));
  }
  if (!std::isfinite(base) || base <= 0.f) {
    return std::nullopt;
  }
  return SpellDamageEffect{ effectId, base, magicEffect.data.resistValue };
}

/*
  THORNSWOOD PATCH (Thornswood #8416, #8432). The caster's perks on the
  effect (its power in the effect's school), then the target's magic
  resistance and the resistance the effect names. See the note above SkillOf.
*/
float DamageOfEffect(const MpActor& aggressor, const MpActor& target,
                     const SpellDamageEffect& effect, float scale)
{
  return PerkEntryPoints::Apply(
           PerkEntryPoints::EntryPoint::kModSpellMagnitude, aggressor,
           { PerkEntryPoints::Subject::Actor(aggressor),
             PerkEntryPoints::Subject::Effect(effect.effectId),
             PerkEntryPoints::Subject::Actor(target) },
           effect.base * scale) *
    TES5DamageFormula::ResistanceMult(target, effect.resistValue);
}

std::vector<SpellDamageEffect> SpellDamageEffectsOf(
  WorldState& world, const espm::LookupResult& spell)
{
  std::vector<SpellDamageEffect> res;
  auto& cache = world.GetEspmCache();
  bool concentration = false;
  if (const auto* spellRecord = espm::Convert<espm::SPEL>(spell.rec)) {
    const auto spellData = spellRecord->GetData(cache);
    concentration = spellData.spellItem &&
      spellData.spellItem->castType == espm::SPEL::CastType::Concentration;
  } else if (const auto* staffRecord = espm::Convert<espm::ENCH>(spell.rec)) {
    // THORNSWOOD PATCH (Thornswood #9591): a staff casts its enchantment.
    const auto staffData = staffRecord->GetData(cache);
    concentration = staffData.enchantmentItem &&
      staffData.enchantmentItem->castType ==
        espm::SPEL::CastType::Concentration;
  } else if (const auto* scrollRecord = espm::Convert<espm::SCRL>(spell.rec)) {
    // Thornswood #10537.
    const auto* settings = scrollRecord->GetData(cache).spellItem;
    concentration = settings &&
      settings->castType == espm::SPEL::CastType::Concentration;
  } else {
    return res;
  }
  for (const auto& effect : spell.GetGlobalEffects(cache)) {
    if (effect.effectId == 0) {
      continue;
    }
    if (const auto damage =
          DamageEffectOf(world, effect.effectId, effect.magnitude,
                         effect.duration, concentration)) {
      res.push_back(*damage);
    }
  }
  return res;
}

float SpellDamageSumOf(const std::vector<SpellDamageEffect>& effects)
{
  float sum = 0.f;
  for (const auto& effect : effects) {
    sum += effect.base;
  }
  return sum;
}

/*
  THORNSWOOD PATCH (#1384). A PIECE AT 120% CONDITION HITS AND HOLDS 5% HARDER.

  Thornswood's gamemode keeps a piece's condition on its name, the way the
  person sees it in the inventory: "Iron Sword (85%)". A plain name is 100%,
  and the most a repair puts a piece at is 120%, which only the half that
  makes the kit can do (docs/systems/durability.md in the Thornswood repo).
  That page's table: at 120% a weapon does 5% more damage and an armour
  piece gives 5% more of its own rating; clothing gets nothing.

  Nothing in this formula read an inventory entry's name before, so the
  numbers never moved. The name is read here the way the gamemode reads it
  (the SUFFIX pattern in its durability block): " (NN%)" at the end, one to
  three digits, held to 0..120. A name without one is 100.
*/
constexpr uint32_t kThornswoodConditionSound = 100;
constexpr uint32_t kThornswoodConditionHighest = 120;
constexpr float kThornswoodHighestConditionMult = 1.05f;

// Where " (NN%)" starts on the end of a name, one to three digits, or npos
// when the name does not end in one.
size_t ThornswoodConditionSuffixAt(const std::string& name)
{
  if (name.size() < 5 || name.compare(name.size() - 2, 2, "%)") != 0) {
    return std::string::npos;
  }
  const size_t open = name.rfind(" (");
  if (open == std::string::npos) {
    return std::string::npos;
  }
  const size_t first = open + 2;
  const size_t last = name.size() - 2; // one past the last digit
  if (last <= first || last - first > 3) {
    return std::string::npos;
  }
  for (size_t i = first; i < last; ++i) {
    if (name[i] < '0' || name[i] > '9') {
      return std::string::npos;
    }
  }
  return open;
}

uint32_t ThornswoodConditionOf(const Inventory::Entry& entry)
{
  if (!entry.name) {
    return kThornswoodConditionSound;
  }
  const std::string& name = *entry.name;
  const size_t open = ThornswoodConditionSuffixAt(name);
  if (open == std::string::npos) {
    return kThornswoodConditionSound;
  }
  uint32_t value = 0;
  for (size_t i = open + 2; i < name.size() - 2; ++i) {
    value = value * 10 + static_cast<uint32_t>(name[i] - '0');
  }
  return std::min(value, kThornswoodConditionHighest);
}

/*
  THORNSWOOD PATCH (Thornswood #8611). A WORN PIECE HITS AND HOLDS LESS.

  Patrick, 22 December 2026 (#8611): a piece below
  100% condition loses weapon damage or its own armour rating evenly with
  its wear, up to 15% at 0%. At 50% a weapon loses 7.5% of its damage
  and an armour piece loses 7.5% of its rating. From 100% to 119%
  a piece is as its record has it, and 120% keeps its 5% (#1384). How fast a
  piece wears and when it breaks are the gamemode's and do not change.
*/
constexpr float kThornswoodMostWornLoss = 0.15f;

float ThornswoodConditionMultOf(const Inventory::Entry& entry)
{
  const uint32_t condition = ThornswoodConditionOf(entry);
  if (condition >= kThornswoodConditionHighest) {
    return kThornswoodHighestConditionMult;
  }
  if (condition >= kThornswoodConditionSound) {
    return 1.f;
  }
  return 1.f -
    kThornswoodMostWornLoss *
    static_cast<float>(kThornswoodConditionSound - condition) /
    static_cast<float>(kThornswoodConditionSound);
}

/*
  THORNSWOOD PATCH (#3151). A CRAFTED PIECE IS CRUDE, FINE OR MASTERWORK.

  Patrick, 22 October 2026: crafted things come in three tiers, crude, fine
  and masterwork, at minus or plus 10%. Thornswood's gamemode rolls the tier
  at the bench and writes it on the piece's name through craftOutput, right
  before any condition: "Iron Sword (Masterwork)", "Iron Sword (Crude) (85%)"
  (CRAFT_QUALITY in its gamemode.js; docs/systems/professions.md). Fine is
  the piece as its record has it and carries nothing. Crude is a tenth less of
  a weapon's damage or an armour piece's own rating, masterwork a tenth more.
*/
constexpr float kThornswoodCrudeMult = 0.9f;
constexpr float kThornswoodMasterworkMult = 1.1f;

float ThornswoodQualityMultOf(const Inventory::Entry& entry)
{
  if (!entry.name) {
    return 1.f;
  }
  std::string name = *entry.name;
  const size_t condition = ThornswoodConditionSuffixAt(name);
  if (condition != std::string::npos) {
    name.resize(condition);
  }
  auto endsWith = [&name](const char* tail) {
    const std::string t(tail);
    return name.size() > t.size() &&
      name.compare(name.size() - t.size(), t.size(), t) == 0;
  };
  if (endsWith(" (Masterwork)")) {
    return kThornswoodMasterworkMult;
  }
  if (endsWith(" (Crude)")) {
    return kThornswoodCrudeMult;
  }
  return 1.f;
}

// What a piece's name does to its one number: its condition (worn below
// 100%, 5% more at 120%) and its quality, together.
float ThornswoodPieceMultOf(const Inventory::Entry& entry)
{
  return ThornswoodConditionMultOf(entry) * ThornswoodQualityMultOf(entry);
}

// Clothing carries no buff. A piece of clothing has no armour rating to
// raise. The current BOD2 format names the armour type explicitly.
bool ThornswoodIsClothing(const espm::ARMO::Data& armorData)
{
  return armorData.bod2.present && armorData.bod2.skill == 2;
}

/*
  THORNSWOOD PATCH (Thornswood #8416, #8432). THE ATTACKER'S AND THE TARGET'S
  OWN VALUES, SKILL AND PERKS.

  This read only the weapon's damage, the target's worn armour and its armour
  enchantments, and a spell's health damage: no value of either actor and no
  perk, so the skill tree's Might and Resilience, a drunk Fortify One-Handed
  or Resist Fire potion, a race's resistance, a ring of Fire Resistance, the
  attacker's skill and every perk changed no hit on the server, which works
  out every hit. These are what the game's own damage takes, the values read
  through ActorCombatValues and the perks through PerkEntryPoints, and the
  numbers are the game's (Skyrim.esm, read 7 Dec 2026):

  - A weapon's damage is multiplied by its skill (One-Handed, Two-Handed or
    Archery): from 1 at skill 0 to the most at skill 100, the most being
    fDamagePCSkillMax for a person (Skyrim.esm: 1.5, so 1 + skill / 200) and
    fDamageSkillMax for an NPC. fDamagePCSkillMin, fDamageSkillMin and
    fDamageSkillMax are in neither master, so the game's own 1, 1 and 3
    hold (the Creation Kit's list of settings). An unarmed blow has no
    skill.
  - AttackDamageMult multiplies a weapon or unarmed blow (start 1).
  - UnarmedDamage adds to the race's unarmed damage (the Khajiit's claws are
    the RaceKhajiitClaws ability, +12).
  - The attacker's perks on Mod Attack Damage, and on Mod Power Attack
    Damage for a power attack, multiply the blow. Every person holds the
    two hidden perks that make a weapon skill's Mod (an enchantment) and
    PowerMod (a potion) each multiply a blow with it by 1 + value / 100.
  - The target's DamageResist adds to its armour rating (Oakflesh, the skill
    tree's Resilience, an armour enchantment), and the attacker's perks on
    Mod Target Damage Resistance change that rating (Bone Breaker).
  - The target's perks on Mod Incoming Damage change what lands.
  - A spell's effect is changed by the caster's perks on Mod Spell Magnitude
    (the hidden perk: the school's PowerMod, by 1 + value / 100).
  - The target's MagicResist, then the value the effect names as its resist
    (FireResist for Fire Damage), each take value / 100 of it away. A
    person's are held to 85, the game's fPlayerMaxResistance, and a
    weakness (below 0) adds.
*/
espm::ActorValue SkillOf(espm::WEAP::AnimType animType)
{
  switch (animType) {
    case espm::WEAP::AnimType::OneHandSword:
    case espm::WEAP::AnimType::OneHandDagger:
    case espm::WEAP::AnimType::OneHandAxe:
    case espm::WEAP::AnimType::OneHandMace:
      return espm::ActorValue::OneHanded;
    case espm::WEAP::AnimType::TwoHandSword:
    case espm::WEAP::AnimType::TwoHandAxe:
      return espm::ActorValue::TwoHanded;
    case espm::WEAP::AnimType::Bow:
    case espm::WEAP::AnimType::Crossbow:
      return espm::ActorValue::Marksman;
    default:
      return espm::ActorValue::None;
  }
}

// The game's fDamagePCSkillMin, fDamageSkillMin and fDamageSkillMax. See the
// note above SkillOf.
constexpr float kPersonSkillLeast = 1.f;
constexpr float kNpcSkillLeast = 1.f;
constexpr float kNpcSkillMost = 3.f;

float SkillDamageMult(const MpActor& attacker, espm::ActorValue skill)
{
  if (skill == espm::ActorValue::None) {
    return 1.f;
  }
  const bool person = attacker.IsCreatedAsPlayer();
  const float least = person ? kPersonSkillLeast : kNpcSkillLeast;
  const float most = person
    ? espm::GetData<espm::GMST>(espm::GMST::kFDamagePCSkillMax,
                                attacker.GetParent())
        .value
    : kNpcSkillMost;
  const float level = ActorCombatValues::Get(attacker, skill);
  return std::max(0.f, least + (most - least) * level / 100.f);
}

// The game's fPlayerMaxResistance. Skyrim.esm carries no GMST of that name,
// so the game's own 85 holds; it is a person's limit, and an NPC's
// resistance goes to 100 (immune), as in the game.
constexpr float kPersonMaxResistance = 85.f;

float ResistMult(const MpActor& target, espm::ActorValue av)
{
  if (av == espm::ActorValue::None) {
    return 1.f;
  }
  const float most = target.IsCreatedAsPlayer() ? kPersonMaxResistance : 100.f;
  const float resist = std::min(ActorCombatValues::Get(target, av), most);
  return 1.f - 0.01f * resist;
}

/*
  THORNSWOOD PATCH (Thornswood #9063). THE GAME'S WHOLE BLOW.

  The formula had a stand-in for each of these, or nothing: a blocked blow
  took a tenth (upstream skymp #460), a bash was dealt as the weapon's swing
  (#1813), a power attack was doubled whatever the attack, a sneak attack
  was 1.3 times whatever the weapon (#463), no difficulty (#461), an armour
  piece gave its record's rating alone (#458) and an arrow did the bow's
  damage without its own (#457). Each part below is the game's, read from
  SkyrimSE.exe 1.6.1170 (the Address Library names in brackets) with the
  numbers its settings hold in the five masters, and the game's own value of
  a setting no master sets:

  - The blow (HitData::Populate): a bash is ActorValueOwner::GetBashDamage;
    any other the weapon's damage, an arrow's or bolt's added for a shot,
    times its skill (#8432), or the race's unarmed damage. Then the attack's
    damage multiplier (RACE ATKD: a Nord's power attacks 2, a dual power
    attack 1.5, a bash 0.5; none for a shot or a hit that names no attack of
    the race), the reference's scale, the attacker's perks on Mod Power
    Attack Damage for a power attack and on Calculate Weapon Damage.
  - The bash: with a shield worn, the shield's rating times fShieldBashPCMin
    0.1 to fShieldBashPCMax 0.25 by the Block skill for a person
    (fShieldBashMin 0.05 to fShieldBashMax 0.25 for an NPC); without one, the
    right hand's weapon's damage (1 with none) times fWeaponBashPCMin 0.1 to
    fWeaponBashPCMax 0.5 (fWeaponBashMin 0.1 to fWeaponBashMax 0.25); then
    the perks on Mod Bashing Damage. No weapon skill.
  - Then the attacker's perks on Mod Attack Damage, the target's on Mod
    Incoming Damage, the sneak attack, and AttackDamageMult.
  - A sneak attack counts only from a person the server sees sneaking, as
    the game gives it only to the player: by the weapon (fCombatSneak...Mult:
    a dagger, sword, axe or mace 3, unarmed, a two-handed weapon, a bow or a
    crossbow 2, a staff 1, a bash 1), then the perks on Mod Sneak Attack
    Mult.
  - The armour (ArmorRatingVisitorBase::Visit, GetArmorFinalRating): each
    worn piece that is not clothing, its rating times its skill's multiplier
    plus ArmorPerks, rounded up, then the wearer's perks on Mod Armor Rating;
    a person's multiplier goes from fArmorRatingPCBase 1 to fArmorRatingPCMax
    1.4 by Light or Heavy Armor, an NPC's from fArmorRatingBase 1 to
    fArmorRatingMax 2.5. What lands is cut by the rating with DamageResist
    times fArmorScalingFactor 0.12 percent, and fArmorBaseFactor 3 percent
    for each piece; the attacker's perks on Mod Target Damage Resistance
    change that cut, which stops at fMaxArmorRating 80 percent. The rating
    of what a person wears counts kPersonArmourWorth times, and an armour
    spell on a person who wears none kUnarmouredSpellWorth times.
  - A block (HitData::GetPercentageBlocked): with a shield, (k + ShieldPerks)
    times the shield's rating times fShieldScalingFactor 0.2 percent, plus
    fShieldBaseFactor 0.45; with a weapon or the hands, k times the blow's
    weapon's damage times fBlockWeaponScaling 0.2 percent, plus
    fBlockWeaponBase 0.3; k is fArmorRatingBase 1 to fArmorRatingMax 2.5 by
    the blocker's Block. A power attack's block is fBlockPowerAttackMult 0.66
    of that, then the blocker's perks on Mod Percent Blocked, and it stops at
    fPlayerMaxResistance 85 percent. A shot is blocked only by a shield.
  - The difficulty (Actor::GetDifficultyMultiplier): what lands on a person
    times fDiffMultHPToPC, on anybody else fDiffMultHPByPC, at Expert, the
    difficulty Thornswood's game is pinned to (skymp5-client
    DisableDifficultySelectionService): 1.5 and 0.75 in the game, the load
    order's when a plugin sets them. A spell's damage to health is
    multiplied by the same (TES5SpellDamageFormulaImpl). The game has one
    person, so it never asks what a person's blow does to another: that is
    fDiffMultHPByPC too, so a person hurts another as they hurt an enemy
    (decided by Patrick, 27 Dec 2026). Until then it was fDiffMultHPToPC,
    twice as much.

  THORNSWOOD PATCH (Thornswood #9089). The rest of the game's blow:

  - A critical hit, after the sneak attack and before AttackDamageMult. Its
    chance in percent is the attacker's CritChance (0 for everybody until
    something adds to it) times the weapon's own share (WEAP CRDT: an iron
    dagger 1, an iron sword 0), and for a weapon, not for fists, times
    0.2: the game's (1 + 1) x fWeaponConditionCriticalChanceMult 0.1. Then
    the attacker's perks on Calculate My Critical Hit Chance (Bladesman sets
    10, 15 or 20 for a sword, so it needs no CritChance) and the target's on
    Mod Enemy Critical Hit Chance. It lands when a roll of 0 to 999 is under
    ten times that, and adds the weapon's critical damage (CRDT: an iron
    sword 3), for fists fCombatUnarmedCritDamageMult 1 times the blow so far,
    after the attacker's perks on Calculate My Critical Hit Damage. A bash
    has no weapon in the game's hit, and no critical.
  - A weapon's resistance (WEAP DNAM), between the armour and the block: the
    value it names, up to 100 percent. None of the 3262 weapons in the five
    masters names one; a plugin's may.

  And the two parts left out on purpose:

  - The killmove: the game deals ten times the damage
    (fCombatKillMoveDamageMult) to somebody already in a killmove, so that it
    kills. On the server nobody is ever hit in one: a killmove is played by
    the blow that has already killed (KillMoves, MpActor::Kill).
  - Bleeding out: the game takes a blow on the player who is bleeding out
    times fCombatPlayerBleedoutHealthDamageMult, which Skyrim.esm sets to 0.
    The server has no bleedout state. Somebody down is Thornswood's own
    state, and the gamemode already lets no blow on them kill or wound.
*/
constexpr const char* kThornswoodDifficultyToPerson = "fDiffMultHPToPCH";
constexpr const char* kThornswoodDifficultyByPerson = "fDiffMultHPByPCH";

// Thornswood #9063 (upstream skymp #461). What lands on the target at
// the game's difficulty: on a person from anybody who is not one
// fDiffMultHPToPCH, on an NPC and between two people fDiffMultHPByPCH, as the
// load order sets them. The game multiplies a spell's damage to health by the
// same.
float ThornswoodDifficultyMult(const MpActor& aggressor, const MpActor& target,
                               WorldState& worldState)
{
  return target.IsCreatedAsPlayer() && !aggressor.IsCreatedAsPlayer()
    ? worldState.GetGameSetting(kThornswoodDifficultyToPerson, 1.5f)
    : worldState.GetGameSetting(kThornswoodDifficultyByPerson, 0.75f);
}

// How many times its own rating a piece protects the person who wears it.
// Skyrim's rule counts on smithing and perks that raise a rating several
// times over, and Thornswood has neither, so a full set stopped about the
// same whatever it was: hide 17 percent, ebony 24. With this a full set of
// hide stops 29, iron 38, steel 43, ebony 53 and Daedric 59 (decided by
// Patrick, 27 Dec 2026: about three times as much, for people only). The
// value DamageResist, a spell's or an enchantment's, counts once, as in the
// game.
constexpr float kPersonArmourWorth = 3.6f;

// An armour spell (Oakflesh, Dragonhide: its effect has Skyrim.esm's keyword
// MagicArmorSpell) is this many times as strong on a person who wears no
// armour, as Skyrim's three Mage Armor perks make it, for every rank of mage
// alike. With any piece of armour on, a shield too, it gives its plain number
// (decided by Patrick, 28 Dec 2026). Nobody has those perks here, so the
// spells' own extra effects that ask for them never land on a person. An NPC
// has them or not by its own record.
constexpr float kUnarmouredSpellWorth = 3.f;
constexpr uint32_t kMagicArmorSpell = 0x1ea72;

// The worn shield's entry: an armour piece with an equip slot.
std::optional<Inventory::Entry> WornShieldOf(const MpActor& actor)
{
  WorldState* worldState = actor.GetParent();
  for (const auto& entry : actor.GetEquipment().inv.entries) {
    if (entry.GetWorn() == Inventory::Worn::None ||
        espm::GetRecordType(entry.baseId, worldState) != espm::ARMO::kType) {
      continue;
    }
    if (espm::GetData<espm::ARMO>(entry.baseId, worldState).equipSlotId > 0) {
      return entry;
    }
  }
  return std::nullopt;
}

// Skyrim.esm's keywords for the kinds of weapon.
constexpr uint32_t kWeapTypeSword = 0x1e711;
constexpr uint32_t kWeapTypeMace = 0x1e714;
constexpr uint32_t kWeapTypeGreatsword = 0x6d931;
constexpr uint32_t kWeapTypeWarhammer = 0x6d930;

class TES5DamageFormulaImpl
{
  using Effects = std::vector<espm::Effects::Effect>;

public:
  TES5DamageFormulaImpl(const MpActor& aggressor_, const MpActor& target_,
                        const HitData& hitData_,
                        const TES5DamageFormula::CriticalRoll& criticalRoll_);

  [[nodiscard]] BlowDamage CalculateBlow() const;

private:
  const MpActor& aggressor;
  const MpActor& target;
  const HitData& hitData;
  const TES5DamageFormula::CriticalRoll& criticalRoll;
  WorldState* espmProvider;
  std::optional<espm::RACE::Data::Attack> attack;

private:
  [[nodiscard]] float Setting(const char* name, float gameDefault) const;
  [[nodiscard]] float GetBaseWeaponDamage() const;
  [[nodiscard]] float CalcWeaponPieceMult() const;
  [[nodiscard]] float CalcAmmoDamage() const;
  [[nodiscard]] float CalcWeaponRating() const;
  [[nodiscard]] float CalcBashDamage() const;
  [[nodiscard]] float DetermineDamageFromSource(uint32_t source) const;
  [[nodiscard]] float CalcAttackerMult() const;
  [[nodiscard]] PerkEntryPoints::Subject Striker() const;
  [[nodiscard]] std::vector<PerkEntryPoints::Subject> BlowTabs() const;
  [[nodiscard]] float CalcUnarmedDamage() const;
  [[nodiscard]] float CalcSneakMult() const;
  [[nodiscard]] bool HasWeaponKeyword(uint32_t keyword) const;
  [[nodiscard]] float CalcCriticalChance() const;
  [[nodiscard]] float CalcCriticalDamage(float blow) const;
  [[nodiscard]] float CalcWeaponResistMult() const;
  [[nodiscard]] float CalcArmorDamagePenalty() const;
  [[nodiscard]] float CalcPercentBlocked() const;
  [[nodiscard]] float CalcDifficultyMult() const;
  // THORNSWOOD PATCH (Thornswood #9823). See HitMods.h.
  [[nodiscard]] float CalcAfterBlockMult() const;
  [[nodiscard]] float CalcDrawMult() const;
  [[nodiscard]] float CalcHeavySetIncomingMult() const;
};

TES5DamageFormulaImpl::TES5DamageFormulaImpl(
  const MpActor& aggressor_, const MpActor& target_, const HitData& hitData_,
  const TES5DamageFormula::CriticalRoll& criticalRoll_)
  : aggressor(aggressor_)
  , target(target_)
  , hitData(hitData_)
  , criticalRoll(criticalRoll_)
  , espmProvider(aggressor.GetParent())
  , attack(ActorCombatValues::AttackOf(aggressor_, hitData_))
{
}

float TES5DamageFormulaImpl::Setting(const char* name, float gameDefault) const
{
  return espmProvider->GetGameSetting(name, gameDefault);
}

float TES5DamageFormulaImpl::GetBaseWeaponDamage() const
{
  const auto weapData =
    espm::GetData<espm::WEAP>(hitData.source, espmProvider);
  if (!weapData.weapData) {
    throw std::runtime_error(
      fmt::format("no weapData for {:#x}", hitData.source));
  }
  return WeaponBaseDamageOf(*espmProvider, hitData.source, weapData);
}

// THORNSWOOD PATCH (#1384, #3151). The weapon the hit was landed with is the
// aggressor's worn entry of hitData.source, in a hand its attack swings
// (Thornswood #9063). When two hands that may have struck hold that same
// weapon (a hit that names no attack, or a dual attack) the hit counts as the
// weaker of the two: a buff is never given for a piece that may not be the
// one that struck, so 120% needs both hands at 120%, and masterwork both
// hands masterwork.
float TES5DamageFormulaImpl::CalcWeaponPieceMult() const
{
  bool worn = false;
  float weakest = 1.f;
  const auto eq = aggressor.GetEquipment();
  for (const auto& entry : eq.inv.entries) {
    const auto hand = entry.GetWorn();
    if (entry.baseId != hitData.source || hand == Inventory::Worn::None) {
      continue;
    }
    if (attack && (hand == Inventory::Worn::Left || hand == Inventory::Worn::Right) &&
        !ActorCombatValues::AttackSwingsHand(
          *attack, hand == Inventory::Worn::Left ? 0 : 1)) {
      continue;
    }
    const float mult = ThornswoodPieceMultOf(entry);
    weakest = worn ? std::min(weakest, mult) : mult;
    worn = true;
  }
  return worn ? weakest : 1.f;
}

// Thornswood #9063 (upstream skymp #457). A shot's arrow or bolt adds its own
// damage to the bow's, as the game's does.
float TES5DamageFormulaImpl::CalcAmmoDamage() const
{
  const auto shot = ActorCombatValues::ShotAmmo(aggressor, hitData);
  const auto ammo = espm::Convert<espm::AMMO>(shot.rec);
  if (!ammo) {
    return 0.f;
  }
  // THORNSWOOD (the package's item damage panel): an arrow's or a bolt's
  // own damage, unless the gamemode set another for it.
  if (const auto value = espmProvider->equipmentBaseOverrides.AmmoDamage(
        shot.ToGlobalId(shot.rec->GetId()))) {
    return *value;
  }
  const float damage = ammo->GetData(espmProvider->GetEspmCache()).damage;
  return std::isfinite(damage) ? damage : 0.f;
}

float TES5DamageFormulaImpl::CalcWeaponRating() const
{
  // THORNSWOOD PATCH (Thornswood #8432): times the weapon's skill. See the
  // note above SkillOf.
  const auto weapData =
    espm::GetData<espm::WEAP>(hitData.source, espmProvider);
  const float skillMult = weapData.weapDNAM
    ? SkillDamageMult(aggressor, SkillOf(weapData.weapDNAM->animType))
    : 1.f;
  return (GetBaseWeaponDamage() * CalcWeaponPieceMult() + CalcAmmoDamage()) *
    skillMult;
}

// Thornswood #9063 (upstream skymp #1813). See the note above WornShieldOf.
float TES5DamageFormulaImpl::CalcBashDamage() const
{
  const bool person = aggressor.IsCreatedAsPlayer();
  float base = 1.f;
  float least = 0.f;
  float most = 0.f;
  if (const auto shield = WornShieldOf(aggressor)) {
    base = static_cast<float>(
             espm::GetData<espm::ARMO>(shield->baseId, espmProvider)
               .baseRatingX100) *
      0.01f * ThornswoodPieceMultOf(*shield);
    least = person ? Setting("fShieldBashPCMin", 0.1f)
                   : Setting("fShieldBashMin", 0.05f);
    most = person ? Setting("fShieldBashPCMax", 0.25f)
                  : Setting("fShieldBashMax", 0.25f);
  } else {
    const auto right = aggressor.GetEquippedWeapon()[1];
    if (right) {
      const auto weapon = espm::GetData<espm::WEAP>(right->baseId, espmProvider);
      if (weapon.weapData) {
        base = WeaponBaseDamageOf(*espmProvider, right->baseId, weapon) *
          ThornswoodPieceMultOf(*right);
      }
    }
    least = person ? Setting("fWeaponBashPCMin", 0.1f)
                   : Setting("fWeaponBashMin", 0.1f);
    most = person ? Setting("fWeaponBashPCMax", 0.5f)
                  : Setting("fWeaponBashMax", 0.25f);
  }
  const float block =
    ActorCombatValues::Get(aggressor, espm::ActorValue::Block);
  const float bash = base * ((most - least) * block * 0.01f + least);
  return PerkEntryPoints::Apply(
    PerkEntryPoints::EntryPoint::kModBashingDamage, aggressor,
    { PerkEntryPoints::Subject::Actor(aggressor),
      PerkEntryPoints::Subject::Weapon(hitData.source) },
    bash);
}

float TES5DamageFormulaImpl::CalcUnarmedDamage() const
{
  const uint32_t raceId = aggressor.GetRaceId();
  // THORNSWOOD PATCH (Thornswood #8416): and the aggressor's UnarmedDamage.
  return std::max(
    0.f,
    espm::GetData<espm::RACE>(raceId, espmProvider).unarmedDamage +
      ActorCombatValues::Get(aggressor, espm::ActorValue::UnarmedDamage));
}

// THORNSWOOD PATCH (Thornswood #8416). See the note above SkillOf.
float TES5DamageFormulaImpl::CalcAttackerMult() const
{
  return std::max(
    0.f,
    ActorCombatValues::Get(aggressor, espm::ActorValue::AttackDamageMult));
}

// Thornswood #9089: the attacker, with the type of the attack it struck with.
PerkEntryPoints::Subject TES5DamageFormulaImpl::Striker() const
{
  return PerkEntryPoints::Subject::Striker(aggressor,
                                           attack ? attack->attackType : 0);
}

// THORNSWOOD PATCH (Thornswood #8432). The tabs of the blow's entry points
// that run from the attacker: the attacker, the weapon, the target.
std::vector<PerkEntryPoints::Subject> TES5DamageFormulaImpl::BlowTabs() const
{
  return { Striker(), PerkEntryPoints::Subject::Weapon(hitData.source),
           PerkEntryPoints::Subject::Actor(target) };
}

float TES5DamageFormulaImpl::DetermineDamageFromSource(uint32_t source) const
{
  return IsUnarmedAttack(source) ? CalcUnarmedDamage() : CalcWeaponRating();
}

// Thornswood #9063 (upstream skymp #463). See the note above WornShieldOf.
float TES5DamageFormulaImpl::CalcSneakMult() const
{
  if (!hitData.isSneakAttack || !aggressor.IsCreatedAsPlayer() ||
      !aggressor.HasSkillUnlock("sneak") ||
      !aggressor.GetAnimationVariableBool("IsSneaking")) {
    return 1.f;
  }
  float mult = 1.f;
  const auto dnam =
    espm::GetData<espm::WEAP>(hitData.source, espmProvider).weapDNAM;
  if (!hitData.isBashAttack && dnam) {
    using AnimType = espm::WEAP::AnimType;
    switch (dnam->animType) {
      case AnimType::Other:
        mult = Setting("fCombatSneakHandMult", 2.f);
        break;
      case AnimType::OneHandSword:
        mult = Setting("fCombatSneak1HSwordMult", 3.f);
        break;
      case AnimType::OneHandDagger:
        mult = Setting("fCombatSneak1HDaggerMult", 3.f);
        // THORNSWOOD PATCH (Thornswood #9823): Assassin. See HitMods.h.
        mult *= HitMods::Of(aggressor, HitMods::kDaggerSneakAttackMult, 1.f);
        break;
      case AnimType::OneHandAxe:
        mult = Setting("fCombatSneak1HAxeMult", 3.f);
        break;
      case AnimType::OneHandMace:
        mult = Setting("fCombatSneak1HMaceMult", 3.f);
        break;
      case AnimType::TwoHandSword:
        mult = Setting("fCombatSneak2HSwordMult", 2.f);
        break;
      case AnimType::TwoHandAxe:
        mult = Setting("fCombatSneak2HAxeMult", 2.f);
        break;
      case AnimType::Bow:
        mult = Setting("fCombatSneakBowMult", 2.f);
        break;
      case AnimType::Staff:
        mult = Setting("fCombatSneakStaffMult", 1.f);
        break;
      case AnimType::Crossbow:
        mult = Setting("fCombatSneakCrossbowMult", 2.f);
        break;
    }
  }
  // THORNSWOOD PATCH (Thornswood #9823): Backstab's points. See HitMods.h.
  mult *= HitMods::Of(aggressor, HitMods::kSneakAttackMult, 1.f);
  return PerkEntryPoints::Apply(
    PerkEntryPoints::EntryPoint::kModSneakAttackMult, aggressor, BlowTabs(),
    mult) * (espmProvider->GetCombatRuleOverrides().sneakAttack / 100.f);
}

// Whether the blow is struck with a weapon of this kind (Skyrim.esm's
// WeapType keywords; a battleaxe and a warhammer have one animation type). A
// bash and a bare hand are struck with none.
bool TES5DamageFormulaImpl::HasWeaponKeyword(uint32_t keyword) const
{
  if (hitData.isBashAttack || IsUnarmedAttack(hitData.source)) {
    return false;
  }
  const auto weapon =
    espmProvider->GetEspm().GetBrowser().LookupById(hitData.source);
  if (!weapon.rec) {
    return false;
  }
  const auto ids = weapon.GetGlobalKeywordIds(espmProvider->GetEspmCache());
  return std::find(ids.begin(), ids.end(), keyword) != ids.end();
}

// Thornswood #9089. The blow's chance of a critical hit, in percent. See the
// note above WornShieldOf.
float TES5DamageFormulaImpl::CalcCriticalChance() const
{
  using PerkEntryPoints::EntryPoint;
  const auto weapon = espm::GetData<espm::WEAP>(hitData.source, espmProvider);
  float chance =
    ActorCombatValues::Get(aggressor, espm::ActorValue::CritChance);
  if (weapon.weapDNAM &&
      weapon.weapDNAM->animType != espm::WEAP::AnimType::Other) {
    chance *= 2.f * Setting("fWeaponConditionCriticalChanceMult", 0.1f);
  }
  if (weapon.criticalChanceMult >= 0.f) {
    chance *= weapon.criticalChanceMult;
  }
  // THORNSWOOD PATCH: a sword's own chance. See HitMods.h.
  if (HasWeaponKeyword(kWeapTypeSword) ||
      HasWeaponKeyword(kWeapTypeGreatsword)) {
    chance += HitMods::Of(aggressor, HitMods::kSwordCriticalChance, 0.f);
  }
  chance = PerkEntryPoints::Apply(EntryPoint::kCalculateMyCriticalHitChance,
                                  aggressor, BlowTabs(), chance);
  return PerkEntryPoints::Apply(
    EntryPoint::kModEnemyCriticalHitChance, target,
    { PerkEntryPoints::Subject::Actor(target),
      PerkEntryPoints::Subject::Weapon(hitData.source), Striker() },
    chance);
}

// Thornswood #9089. What a critical hit adds to the blow, 0 when this one is
// not critical. See the note above WornShieldOf.
float TES5DamageFormulaImpl::CalcCriticalDamage(float blow) const
{
  if (hitData.isBashAttack) {
    return 0.f;
  }
  const float chance = CalcCriticalChance();
  if (!(chance > 0.f) ||
      static_cast<float>(criticalRoll()) >= std::floor(chance * 10.f)) {
    return 0.f;
  }
  const float own = IsUnarmedAttack(hitData.source)
    ? blow * Setting("fCombatUnarmedCritDamageMult", 1.f)
    : static_cast<float>(
        espm::GetData<espm::WEAP>(hitData.source, espmProvider)
          .criticalDamage);
  const float added =
    std::max(0.f,
             PerkEntryPoints::Apply(
               PerkEntryPoints::EntryPoint::kCalculateMyCriticalHitDamage,
               aggressor, BlowTabs(), own));
  spdlog::info("critical hit: {:x} on {:x} with {:x} at {:.1f}%: {:.2f} added",
               aggressor.GetFormId(), target.GetFormId(), hitData.source,
               chance, added);
  return added;
}

// Thornswood #9089. What of the blow gets past the value that resists its
// weapon. See the note above WornShieldOf.
float TES5DamageFormulaImpl::CalcWeaponResistMult() const
{
  if (hitData.isBashAttack) {
    return 1.f;
  }
  const auto av =
    espm::GetData<espm::WEAP>(hitData.source, espmProvider).resist;
  if (av == espm::ActorValue::None) {
    return 1.f;
  }
  const float resist = ActorCombatValues::Get(target, av);
  return 1.f - std::clamp(resist, 0.f, 100.f) * 0.01f;
}

// What of the blow gets through the target's armour (upstream skymp #458).
// See the note above WornShieldOf.
float TES5DamageFormulaImpl::CalcArmorDamagePenalty() const
{
  const bool person = target.IsCreatedAsPlayer();
  const float least = person ? Setting("fArmorRatingPCBase", 1.f)
                             : Setting("fArmorRatingBase", 1.f);
  const float most = person ? Setting("fArmorRatingPCMax", 1.4f)
                            : Setting("fArmorRatingMax", 2.5f);
  const float perks =
    ActorCombatValues::Get(target, espm::ActorValue::ArmorPerks);

  float rating = 0.f;
  size_t pieces = 0;
  for (const auto& entry : target.GetEquipment().inv.entries) {
    if (entry.GetWorn() == Inventory::Worn::None ||
        espm::GetRecordType(entry.baseId, espmProvider) !=
          espm::ARMO::kType) {
      continue;
    }
    const auto armorData =
      espm::GetData<espm::ARMO>(entry.baseId, espmProvider);
    if (ThornswoodIsClothing(armorData) ||
        (!armorData.bod2.present && armorData.bodt.present &&
         armorData.bodt.skill == 2)) {
      continue;
    }
    const auto& body = armorData.bod2.present ? armorData.bod2 : armorData.bodt;
    const float skill = ActorCombatValues::Get(
      target,
      body.skill == 1 ? espm::ActorValue::HeavyArmor
                      : espm::ActorValue::LightArmor);
    const float skillMult = least + (most - least) * skill * 0.01f;
    // THORNSWOOD PATCH (#1384, #3151, #8611): 5% more of this piece's own
    // rating at 120% condition, up to 15% less as it wears below 100%,
    // and a tenth less or more for crude or masterwork. The piece's
    // enchantment is not its rating: it is on the wearer's DamageResist,
    // with every other constant effect the wearer has (Thornswood #8416).
    const float own = static_cast<float>(armorData.baseRatingX100) * 0.01f *
      ThornswoodPieceMultOf(entry);
    const float piece = std::ceil(own * (perks + skillMult));
    rating += PerkEntryPoints::Apply(
                PerkEntryPoints::EntryPoint::kModArmorRating, target,
                { PerkEntryPoints::Subject::Actor(target),
                  PerkEntryPoints::Subject::Item(entry.baseId) },
                piece) *
      (person ? kPersonArmourWorth : 1.f);
    ++pieces;
  }

  // THORNSWOOD PATCH (Thornswood #8416). The target's DamageResist is on its
  // armour rating, as in the game. A rating under 0 protects no less than
  // none.
  rating += ActorCombatValues::Get(target, espm::ActorValue::DamageResist);
  if (person && pieces == 0) {
    rating += (kUnarmouredSpellWorth - 1.f) *
      target.GetHeldValueDeltaOf(espm::ActorValue::DamageResist,
                                 kMagicArmorSpell);
  }
  rating = std::max(rating, 0.f);

  float cut = rating * Setting("fArmorScalingFactor", 0.12f) * 0.01f +
    static_cast<float>(pieces) * Setting("fArmorBaseFactor", 0.03f);
  // THORNSWOOD PATCH (Thornswood #8432). The attacker's perks on Mod Target
  // Damage Resistance (Bone Breaker: a mace ignores a quarter of it).
  cut = PerkEntryPoints::Apply(
    PerkEntryPoints::EntryPoint::kModTargetDamageResistance, aggressor,
    BlowTabs(), cut);
  // THORNSWOOD PATCH: a mace's or hammer's quarter less, and Lethal Aim. See
  // HitMods.h.
  if (ActorCombatValues::IsBowOrCrossbowShot(*espmProvider, hitData)) {
    cut *= HitMods::Of(aggressor, HitMods::kBowArmourMult, 1.f);
  } else if (HasWeaponKeyword(kWeapTypeMace) ||
             HasWeaponKeyword(kWeapTypeWarhammer)) {
    cut *= HitMods::Of(aggressor, HitMods::kBluntArmourMult, 1.f);
  }
  cut = std::min(cut, Setting("fMaxArmorRating", 80.f) * 0.01f);
  return 1.f - cut;
}

// What part of the blow the target's block takes (upstream skymp #460). See
// the note above WornShieldOf.
float TES5DamageFormulaImpl::CalcPercentBlocked() const
{
  // THORNSWOOD: a person who raised the block just in time stops all of it.
  // See MpActor::IsBlockJustRaised.
  if (hitData.isPerfectBlock) {
    return 1.f;
  }
  // THORNSWOOD PATCH (Thornswood #9823): Shield Wall. A blocked arrow or bolt
  // lands nothing, with a shield or without. See HitMods.h.
  if (HitMods::Of(target, HitMods::kBlockStopsShots, 0.f) > 0.f &&
      ActorCombatValues::IsBowOrCrossbowShot(*espmProvider, hitData)) {
    return 1.f;
  }
  const float block = ActorCombatValues::Get(target, espm::ActorValue::Block);
  const float least = Setting("fArmorRatingBase", 1.f);
  const float k =
    least + (Setting("fArmorRatingMax", 2.5f) - least) * block * 0.01f;

  float blocked = 0.f;
  if (const auto shield = WornShieldOf(target)) {
    const float rating = static_cast<float>(
                           espm::GetData<espm::ARMO>(shield->baseId,
                                                     espmProvider)
                             .baseRatingX100) *
      0.01f * ThornswoodPieceMultOf(*shield);
    blocked =
      (k + ActorCombatValues::Get(target, espm::ActorValue::ShieldPerks)) *
        rating * Setting("fShieldScalingFactor", 0.2f) * 0.01f +
      Setting("fShieldBaseFactor", 0.45f);
  } else if (ActorCombatValues::IsBowOrCrossbowShot(*espmProvider, hitData)) {
    return 0.f;
  } else {
    // The blow's weapon's own damage: none for a bash, the unarmed record's
    // 0 for a blow with no weapon.
    float weapon = 0.f;
    if (!hitData.isBashAttack) {
      const auto data = espm::GetData<espm::WEAP>(hitData.source, espmProvider);
      weapon = WeaponBaseDamageOf(*espmProvider, hitData.source, data);
    }
    blocked = k * weapon * Setting("fBlockWeaponScaling", 0.2f) * 0.01f +
      Setting("fBlockWeaponBase", 0.3f);
  }
  if (hitData.isPowerAttack) {
    blocked *= Setting("fBlockPowerAttackMult", 0.66f);
  }
  blocked = PerkEntryPoints::Apply(
    PerkEntryPoints::EntryPoint::kModPercentBlocked, target,
    { PerkEntryPoints::Subject::Actor(target) }, blocked);
  return std::min(blocked, Setting("fPlayerMaxResistance", 85.f) * 0.01f);
}

// THORNSWOOD PATCH (Thornswood #9823): Riposte. The attacker's first blow
// within afterBlockSeconds of a hit it blocked (ActionListener::OnHit keeps
// when, and lets it go at the attacker's next blow). See HitMods.h.
float TES5DamageFormulaImpl::CalcAfterBlockMult() const
{
  const float mult = HitMods::Of(aggressor, HitMods::kAfterBlockMult, 1.f);
  const float seconds =
    HitMods::Of(aggressor, HitMods::kAfterBlockSeconds, 0.f);
  const auto at = aggressor.GetLastBlockedHitAt();
  if (mult == 1.f || !(seconds > 0.f) || !at || !espmProvider) {
    return 1.f;
  }
  const auto since = espmProvider->GetTimerNow() - *at;
  return since >= std::chrono::system_clock::duration::zero() &&
      since <= std::chrono::duration_cast<std::chrono::system_clock::duration>(
                 std::chrono::duration<float>(seconds))
    ? mult
    : 1.f;
}

// THORNSWOOD PATCH (Thornswood #9823): Juggernaut. The target wears a
// cuirass (BOD2 body, 0x4) and every armour piece it wears is heavy; clothing
// is not armour and does not count either way. See HitMods.h.
float TES5DamageFormulaImpl::CalcHeavySetIncomingMult() const
{
  const float mult = HitMods::Of(target, HitMods::kHeavySetIncomingMult, 1.f);
  if (mult == 1.f || !espmProvider) {
    return 1.f;
  }
  constexpr uint32_t kBodyFlag = 0x4;
  bool cuirass = false;
  for (const auto& entry : target.GetEquipment().inv.entries) {
    if (entry.GetWorn() == Inventory::Worn::None ||
        espm::GetRecordType(entry.baseId, espmProvider) !=
          espm::ARMO::kType) {
      continue;
    }
    const auto armorData =
      espm::GetData<espm::ARMO>(entry.baseId, espmProvider);
    if (ThornswoodIsClothing(armorData)) {
      continue;
    }
    const auto& body = armorData.bod2.present ? armorData.bod2 : armorData.bodt;
    if (body.skill == 2) {
      continue;
    }
    if (body.skill != 1) {
      return 1.f;
    }
    cuirass = cuirass || (body.bodyPartFlags & kBodyFlag) != 0;
  }
  return cuirass ? mult : 1.f;
}

// THORNSWOOD PATCH (Thornswood #10560, #9823). A shot does as much of its
// damage as its bow was drawn, as in the game: 0.35 of it let go at once (the
// game's fArrowMinPower), all of it from a full draw or a crossbow. Deadeye
// adds to the full one. See HitMods.h.
float TES5DamageFormulaImpl::CalcDrawMult() const
{
  // A full draw comes as 1; a frame short of it is as good.
  constexpr float kFullDraw = 0.99f;
  if (hitData.isBashAttack || IsUnarmedAttack(hitData.source)) {
    return 1.f;
  }
  const auto weapon =
    espm::GetData<espm::WEAP>(hitData.source, espmProvider).weapDNAM;
  if (!weapon ||
      (weapon->animType != espm::WEAP::AnimType::Bow &&
       weapon->animType != espm::WEAP::AnimType::Crossbow)) {
    return 1.f;
  }
  return hitData.shotPower >= kFullDraw
    ? HitMods::Of(aggressor, HitMods::kFullDrawMult, 1.f)
    : hitData.shotPower;
}

// Thornswood #9063 (upstream skymp #461). See the note above WornShieldOf.
float TES5DamageFormulaImpl::CalcDifficultyMult() const
{
  return ThornswoodDifficultyMult(aggressor, target, *espmProvider);
}

BlowDamage TES5DamageFormulaImpl::CalculateBlow() const
{
  using PerkEntryPoints::EntryPoint;
  // The blow (HitData::Populate).
  float damage = hitData.isBashAttack
    ? CalcBashDamage()
    : DetermineDamageFromSource(hitData.source);
  damage *= attack ? attack->damageMult : 1.f;
  damage *= CalcDrawMult();
  damage *= ActorCombatValues::ReferenceScale(aggressor);
  if (hitData.isPowerAttack) {
    damage = PerkEntryPoints::Apply(EntryPoint::kModPowerAttackDamage,
                                    aggressor, BlowTabs(), damage);
  }
  damage = PerkEntryPoints::Apply(EntryPoint::kCalculateWeaponDamage,
                                  aggressor, BlowTabs(), damage);

  // THORNSWOOD PATCH (Thornswood #8432): the perks of both. See the note
  // above SkillOf.
  damage = PerkEntryPoints::Apply(EntryPoint::kModAttackDamage, aggressor,
                                  BlowTabs(), damage);
  damage = PerkEntryPoints::Apply(
    EntryPoint::kModIncomingDamage, target,
    { PerkEntryPoints::Subject::Actor(target), Striker(),
      PerkEntryPoints::Subject::Weapon(hitData.source) },
    damage);
  damage *= CalcSneakMult();
  damage += CalcCriticalDamage(damage);
  damage *= CalcAttackerMult();
  // THORNSWOOD PATCH (Thornswood #9823): Riposte and Juggernaut.
  damage *= CalcAfterBlockMult();
  damage *= CalcHeavySetIncomingMult();

  // What lands: through the armour and the block, at the difficulty.
  damage *= CalcArmorDamagePenalty();
  damage *= CalcWeaponResistMult();
  const float blocked = hitData.isHitBlocked ? CalcPercentBlocked() : 0.f;
  BlowDamage blow{ damage * (1.f - blocked), damage * blocked };
  blow.Scale(CalcDifficultyMult());
  return blow;
}

class TES5SpellDamageFormulaImpl
{
  using Effects = std::vector<espm::Effects::Effect>;

public:
  TES5SpellDamageFormulaImpl(const MpActor& aggressor_, const MpActor& target_,
                             const SpellCastData& spellCastData_);

  [[nodiscard]] float CalculateDamage() const;

private:
  const MpActor& aggressor;
  const MpActor& target;
  const SpellCastData& spellCastData;
  WorldState* espmProvider;

private:
  [[nodiscard]] float GetBaseSpellDamage() const;
};

TES5SpellDamageFormulaImpl::TES5SpellDamageFormulaImpl(
  const MpActor& aggressor_, const MpActor& target_,
  const SpellCastData& spellCastData_)
  : aggressor(aggressor_)
  , target(target_)
  , spellCastData(spellCastData_)
  , espmProvider(aggressor.GetParent())
{
}

float TES5SpellDamageFormulaImpl::GetBaseSpellDamage() const
{
  // THORNSWOOD PATCH (Thornswood #8378). Each effect by its global id: the
  // spell's EFIDs are in its own plugin's numbering, so a plugin's own
  // damage effect was looked up as another record or none.
  const auto spell =
    espmProvider->GetEspm().GetBrowser().LookupById(spellCastData.spell);
  if (!spell.rec ||
      (spell.rec->GetType() != espm::SPEL::kType &&
       spell.rec->GetType() != espm::ENCH::kType &&
       spell.rec->GetType() != espm::SCRL::kType)) {
    throw std::runtime_error(fmt::format(
      "Expected record {:#x} to be SPEL, ENCH or SCRL", spellCastData.spell));
  }

  // THORNSWOOD (the package's spell damage panel): the effects and their
  // base damage (SpellDamageEffectsOf), scaled to the spell's override.
  const auto effects = SpellDamageEffectsOf(*espmProvider, spell);
  float scale = 1.f;
  const auto& overrides = espmProvider->spellDamageOverrides;
  if (const auto it = overrides.find(spellCastData.spell);
      it != overrides.end()) {
    const float sum = SpellDamageSumOf(effects);
    scale = sum > 0.f ? it->second / sum : 0.f;
  }

  float damage = 0.f;
  for (const auto& effect : effects) {
    damage += DamageOfEffect(aggressor, target, effect, scale);
  }
  return damage;
}

float TES5SpellDamageFormulaImpl::CalculateDamage() const
{
  // Thornswood #9063: at the difficulty, as a blow.
  return GetBaseSpellDamage() *
    ThornswoodDifficultyMult(aggressor, target, *espmProvider);
}

}

TES5DamageFormula::TES5DamageFormula(CriticalRoll criticalRoll_)
  : criticalRoll(std::move(criticalRoll_))
{
}

TES5DamageFormula::CriticalRoll TES5DamageFormula::RandomCriticalRoll()
{
  return
    [generator = std::mt19937{ std::random_device{}() },
     thousand = std::uniform_int_distribution<uint32_t>(0, 999)]() mutable {
      return thousand(generator);
    };
}

float TES5DamageFormula::GetBaseSpellDamage(WorldState& worldState,
                                            const espm::LookupResult& spell)
{
  return internal::SpellDamageSumOf(
    internal::SpellDamageEffectsOf(worldState, spell));
}

float TES5DamageFormula::CalculateDamage(const MpActor& aggressor,
                                         const MpActor& target,
                                         const HitData& hitData) const
{
  return CalculateBlow(aggressor, target, hitData).landed;
}

BlowDamage TES5DamageFormula::CalculateBlow(const MpActor& aggressor,
                                            const MpActor& target,
                                            const HitData& hitData) const
{
  return internal::TES5DamageFormulaImpl(aggressor, target, hitData,
                                         criticalRoll)
    .CalculateBlow();
}

float TES5DamageFormula::CalculateDamage(
  const MpActor& aggressor, const MpActor& target,
  const SpellCastData& spellCastData) const
{
  return internal::TES5SpellDamageFormulaImpl(aggressor, target, spellCastData)
    .CalculateDamage();
}

float TES5DamageFormula::ResistanceMult(const MpActor& target,
                                        espm::ActorValue resistValue)
{
  float mult = internal::ResistMult(target, espm::ActorValue::MagicResist);
  if (resistValue != espm::ActorValue::MagicResist) {
    mult *= internal::ResistMult(target, resistValue);
  }
  return mult;
}

float TES5DamageFormula::ValueResistanceMult(const MpActor& target,
                                             espm::ActorValue resistValue)
{
  return internal::ResistMult(target, resistValue);
}

float TES5DamageFormula::EffectDamage(const MpActor& aggressor,
                                      const MpActor& target, uint32_t effectId,
                                      float magnitude, uint32_t duration)
{
  auto& world = *aggressor.GetParent();
  constexpr bool kConcentration = false;
  const auto effect = internal::DamageEffectOf(world, effectId, magnitude,
                                               duration, kConcentration);
  return effect ? internal::DamageOfEffect(aggressor, target, *effect, 1.f) *
      internal::ThornswoodDifficultyMult(aggressor, target, world)
                : 0.f;
}
