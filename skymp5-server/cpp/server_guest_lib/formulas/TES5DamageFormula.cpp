#include "TES5DamageFormula.h"

#include "ActorCombatValues.h"
#include "HitData.h"
#include "MpActor.h"
#include "PerkEntryPoints.h"
#include "SpellCastData.h"
#include "WorldState.h"
#include "libespm/espm.h"

#include <algorithm>
#include <fmt/format.h>
#include <stdexcept>
#include <string>
#include <utility>

namespace internal {

bool IsUnarmedAttack(const uint32_t sourceFormId)
{
  return sourceFormId == 0x1f4;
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

  Patrick, 13 December 2026 (answer C on q-8611-wear-penalty): a piece below
  100% condition loses weapon damage or its own armour rating evenly with
  its wear, up to a quarter at 0%. At 50% a weapon does an eighth less damage
  and an armour piece gives an eighth less of its rating. From 100% to 119%
  a piece is as its record has it, and 120% keeps its 5% (#1384). How fast a
  piece wears and when it breaks are the gamemode's and do not change.
*/
constexpr float kThornswoodMostWornLoss = 0.25f;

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

class TES5DamageFormulaImpl
{
  using Effects = std::vector<espm::Effects::Effect>;

public:
  TES5DamageFormulaImpl(const MpActor& aggressor_, const MpActor& target_,
                        const HitData& hitData_);

  [[nodiscard]] float CalculateDamage() const;

private:
  const MpActor& aggressor;
  const MpActor& target;
  const HitData& hitData;
  WorldState* espmProvider;

private:
  [[nodiscard]] float GetBaseWeaponDamage() const;
  [[nodiscard]] float CalcWeaponPieceMult() const;
  [[nodiscard]] float CalcWeaponRating() const;
  [[nodiscard]] float CalcArmorRatingComponent(
    const Inventory::Entry& opponentEquipmentEntry) const;
  [[nodiscard]] float CalcOpponentArmorRating() const;
  [[nodiscard]] float DetermineDamageFromSource(uint32_t source) const;
  [[nodiscard]] float CalcAttackerMult() const;
  [[nodiscard]] std::vector<PerkEntryPoints::Subject> BlowTabs() const;
  [[nodiscard]] float CalcUnarmedDamage() const;
  [[nodiscard]] float CalcArmorDamagePenalty() const;
};

TES5DamageFormulaImpl::TES5DamageFormulaImpl(const MpActor& aggressor_,
                                             const MpActor& target_,
                                             const HitData& hitData_)
  : aggressor(aggressor_)
  , target(target_)
  , hitData(hitData_)
  , espmProvider(aggressor.GetParent())
{
}

float TES5DamageFormulaImpl::GetBaseWeaponDamage() const
{
  const auto weapData =
    espm::GetData<espm::WEAP>(hitData.source, espmProvider);
  if (!weapData.weapData) {
    throw std::runtime_error(
      fmt::format("no weapData for {:#x}", hitData.source));
  }
  return weapData.weapData->damage;
}

// THORNSWOOD PATCH (#1384, #3151). The weapon the hit was landed with is the
// aggressor's worn entry of hitData.source. HitData carries no hand, so when
// both hands hold that same weapon the hit counts as the weaker of the two:
// a buff is never given for a piece that may not be the one that struck, so
// 120% needs both hands at 120%, and masterwork both hands masterwork.
float TES5DamageFormulaImpl::CalcWeaponPieceMult() const
{
  bool worn = false;
  float weakest = 1.f;
  const auto eq = aggressor.GetEquipment();
  for (const auto& entry : eq.inv.entries) {
    if (entry.baseId != hitData.source ||
        entry.GetWorn() == Inventory::Worn::None) {
      continue;
    }
    const float mult = ThornswoodPieceMultOf(entry);
    weakest = worn ? std::min(weakest, mult) : mult;
    worn = true;
  }
  return worn ? weakest : 1.f;
}

float TES5DamageFormulaImpl::CalcWeaponRating() const
{
  // TODO(#457): take other components into account
  // THORNSWOOD PATCH (Thornswood #8432): times the weapon's skill. See the
  // note above SkillOf.
  const auto weapData =
    espm::GetData<espm::WEAP>(hitData.source, espmProvider);
  const float skillMult = weapData.weapDNAM
    ? SkillDamageMult(aggressor, SkillOf(weapData.weapDNAM->animType))
    : 1.f;
  return GetBaseWeaponDamage() * CalcWeaponPieceMult() * skillMult;
}

float TES5DamageFormulaImpl::CalcArmorRatingComponent(
  const Inventory::Entry& opponentEquipmentEntry) const
{
  if (opponentEquipmentEntry.GetWorn() != Inventory::Worn::None &&
      espm::GetRecordType(opponentEquipmentEntry.baseId, espmProvider) ==
        espm::ARMO::kType) {
    const auto armorData =
      espm::GetData<espm::ARMO>(opponentEquipmentEntry.baseId, espmProvider);
    // TODO(#458): take other components into account
    auto ac = static_cast<float>(armorData.baseRatingX100) / 100;
    // THORNSWOOD PATCH (#1384, #3151, #8611): 5% more of this piece's own
    // rating at 120% condition, up to a quarter less as it wears below 100%,
    // and a tenth less or more for crude or masterwork.
    if (!ThornswoodIsClothing(armorData)) {
      ac *= ThornswoodPieceMultOf(opponentEquipmentEntry);
    }
    // THORNSWOOD PATCH (Thornswood #8416). The piece's enchantment is not
    // its rating: it is on the wearer's DamageResist, with every other
    // constant effect the wearer has (CalcOpponentArmorRating).
    return ac;
  }
  return 0;
}

float TES5DamageFormulaImpl::CalcOpponentArmorRating() const
{
  float combinedArmorRating = 0;
  auto eq = target.GetEquipment();
  for (auto& entry : eq.inv.entries) {
    combinedArmorRating += CalcArmorRatingComponent(entry);
  }
  // THORNSWOOD PATCH (Thornswood #8416). The target's DamageResist is on its
  // armour rating, as in the game. A rating under 0 protects no less than
  // none.
  combinedArmorRating +=
    ActorCombatValues::Get(target, espm::ActorValue::DamageResist);
  // THORNSWOOD PATCH (Thornswood #8432). The attacker's perks on Mod Target
  // Damage Resistance (Bone Breaker: a mace ignores a quarter of it).
  combinedArmorRating = PerkEntryPoints::Apply(
    PerkEntryPoints::EntryPoint::kModTargetDamageResistance, aggressor,
    BlowTabs(), combinedArmorRating);
  return std::max(combinedArmorRating, 0.f);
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

// THORNSWOOD PATCH (Thornswood #8432). The tabs of the blow's entry points
// that run from the attacker: the attacker, the weapon, the target.
std::vector<PerkEntryPoints::Subject> TES5DamageFormulaImpl::BlowTabs() const
{
  return { PerkEntryPoints::Subject::Actor(aggressor),
           PerkEntryPoints::Subject::Weapon(hitData.source),
           PerkEntryPoints::Subject::Actor(target) };
}

float TES5DamageFormulaImpl::DetermineDamageFromSource(uint32_t source) const
{
  return IsUnarmedAttack(source) ? CalcUnarmedDamage() : CalcWeaponRating();
}

float TES5DamageFormulaImpl::CalcArmorDamagePenalty() const
{
  // TODO(#457): weapon rating is probably not only component of incomingDamage
  // Replace this with another issue reference upon investigation
  const float maxArmorRating =
    espm::GetData<espm::GMST>(espm::GMST::kFMaxArmorRating, espmProvider)
      .value;
  const float armorScalingFactor =
    espm::GetData<espm::GMST>(espm::GMST::kFArmorScalingFactor, espmProvider)
      .value;
  return 0.01f *
    (100.f -
     std::min<float>(CalcOpponentArmorRating() * armorScalingFactor,
                     maxArmorRating));
}

float TES5DamageFormulaImpl::CalculateDamage() const
{
  const float incomingDamage = DetermineDamageFromSource(hitData.source);

  // TODO(#461): add difficulty multiplier
  // TODO(#463): add sneak modifier
  // THORNSWOOD PATCH (Thornswood #8432): the perks of both. See the note
  // above SkillOf.
  using PerkEntryPoints::EntryPoint;
  float damage =
    PerkEntryPoints::Apply(EntryPoint::kModAttackDamage, aggressor, BlowTabs(),
                           incomingDamage * CalcAttackerMult());
  if (hitData.isPowerAttack) {
    damage = PerkEntryPoints::Apply(EntryPoint::kModPowerAttackDamage,
                                    aggressor, BlowTabs(), damage);
  }
  damage *= CalcArmorDamagePenalty();
  damage = PerkEntryPoints::Apply(
    EntryPoint::kModIncomingDamage, target,
    { PerkEntryPoints::Subject::Actor(target),
      PerkEntryPoints::Subject::Actor(aggressor),
      PerkEntryPoints::Subject::Weapon(hitData.source) },
    damage);

  if (hitData.isPowerAttack) {
    damage *= 2.f;
  }

  if (hitData.isHitBlocked) {
    // TODO(#460): implement correct block formula
    damage *= 0.1f;
  }

  if (hitData.isSneakAttack) {
    // TODO(GM-613): get from GameSettings
    damage *= 1.3f;
  }

  return damage;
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
  if (!spell.rec || spell.rec->GetType() != "SPEL") {
    throw std::runtime_error(
      fmt::format("Expected record {:#x} to be SPEL", spellCastData.spell));
  }

  float damage = 0.f;

  for (const auto& effect :
       spell.GetGlobalEffects(espmProvider->GetEspmCache())) {

    if (effect.effectId == 0) {
      continue;
    }

    auto magicEffect =
      espm::GetData<espm::MGEF>(effect.effectId, espmProvider);

    const bool needAddDamage =
      magicEffect.data.IsFlagSet(espm::MGEF::Flags::Hostile) ||
      magicEffect.data.IsFlagSet(espm::MGEF::Flags::Detrimental);

    if (needAddDamage &&
        magicEffect.data.primaryAV == espm::ActorValue::Health) {
      // THORNSWOOD PATCH (Thornswood #8416, #8432). The caster's perks on
      // the effect (its power in the effect's school), then the target's
      // magic resistance and the resistance the effect names. See the note
      // above SkillOf.
      float magnitude = PerkEntryPoints::Apply(
        PerkEntryPoints::EntryPoint::kModSpellMagnitude, aggressor,
        { PerkEntryPoints::Subject::Actor(aggressor),
          PerkEntryPoints::Subject::Effect(effect.effectId),
          PerkEntryPoints::Subject::Actor(target) },
        effect.magnitude);
      magnitude *= ResistMult(target, espm::ActorValue::MagicResist);
      if (magicEffect.data.resistValue != espm::ActorValue::MagicResist) {
        magnitude *= ResistMult(target, magicEffect.data.resistValue);
      }
      damage += magnitude;
    }
  }
  return damage;
}

float TES5SpellDamageFormulaImpl::CalculateDamage() const
{
  return GetBaseSpellDamage();
}

}

float TES5DamageFormula::CalculateDamage(const MpActor& aggressor,
                                         const MpActor& target,
                                         const HitData& hitData) const
{
  return internal::TES5DamageFormulaImpl(aggressor, target, hitData)
    .CalculateDamage();
}

float TES5DamageFormula::CalculateDamage(
  const MpActor& aggressor, const MpActor& target,
  const SpellCastData& spellCastData) const
{
  return internal::TES5SpellDamageFormulaImpl(aggressor, target, spellCastData)
    .CalculateDamage();
}
