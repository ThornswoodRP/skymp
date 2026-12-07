#include "TES5DamageFormula.h"

#include "ActorCombatValues.h"
#include "HitData.h"
#include "MpActor.h"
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

bool ThornswoodAtHighestCondition(const Inventory::Entry& entry)
{
  return ThornswoodConditionOf(entry) >= kThornswoodConditionHighest;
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

// What a piece's name does to its one number: its condition at 120% and its
// quality, together.
float ThornswoodPieceMultOf(const Inventory::Entry& entry)
{
  return (ThornswoodAtHighestCondition(entry) ? kThornswoodHighestConditionMult
                                              : 1.f) *
    ThornswoodQualityMultOf(entry);
}

// Clothing carries no buff. BOD2 holds the armour type (0 light, 1 heavy,
// 2 clothing) after the body part flags. The BODT read in ARMO.cpp keeps its
// general flags in that slot rather than the type, so it is not asked; a
// piece of clothing has no armour rating to raise in any case.
bool ThornswoodIsClothing(const espm::ARMO::Data& armorData)
{
  return armorData.bod2.present && armorData.bod2.skill == 2;
}

/*
  THORNSWOOD PATCH (Thornswood #8416). THE ATTACKER'S AND THE TARGET'S OWN
  VALUES.

  This read only the weapon's damage, the target's worn armour and its armour
  enchantments, and a spell's health damage: no value of either actor, so the
  skill tree's Might and Resilience, a drunk Fortify One-Handed or Resist Fire
  potion, a race's resistance and a ring of Fire Resistance changed no hit on
  the server, which works out every hit. These are the values the game's own
  damage takes, read through ActorCombatValues, and the numbers are the
  game's (Skyrim.esm, read 7 Dec 2026):

  - AttackDamageMult multiplies a weapon or unarmed blow (start 1).
  - UnarmedDamage adds to the race's unarmed damage (the Khajiit's claws are
    the RaceKhajiitClaws ability, +12).
  - A weapon's skill Mod and PowerMod each multiply a blow with it by
    1 + value / 100, as the game's two hidden perks do (entry point Mod
    Attack Damage, by the weapon's type): PerkSkillBoosts for the Mod an
    enchantment fortifies, AlchemySkillBoosts for the PowerMod a potion
    fortifies.
  - The target's DamageResist adds to its armour rating (Oakflesh, the skill
    tree's Resilience, an armour enchantment).
  - A spell's school PowerMod multiplies its damage by 1 + value / 100
    (AlchemySkillBoosts, Mod Spell Magnitude, by the spell's school).
  - The target's MagicResist, then the value the effect names as its resist
    (FireResist for Fire Damage), each take value / 100 of it away. A
    person's are held to 85, the game's fPlayerMaxResistance, and a
    weakness (below 0) adds.

  NOT TAKEN, and said: the weapon skill's own level (1 + skill / 200), because
  the server holds no person's skill level and reads no NPC's; and perks.
  Thornswood #8432 holds what that needs.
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

// The value an enchantment fortifies for a skill, and the one a potion does.
std::pair<espm::ActorValue, espm::ActorValue> ModsOf(espm::ActorValue skill)
{
  switch (skill) {
    case espm::ActorValue::OneHanded:
      return { espm::ActorValue::OneHandedMod,
               espm::ActorValue::OneHandedPowerMod };
    case espm::ActorValue::TwoHanded:
      return { espm::ActorValue::TwoHandedMod,
               espm::ActorValue::TwoHandedPowerMod };
    case espm::ActorValue::Marksman:
      return { espm::ActorValue::MarksmanMod,
               espm::ActorValue::MarksmanPowerMod };
    default:
      return { espm::ActorValue::None, espm::ActorValue::None };
  }
}

espm::ActorValue SchoolPowerOf(espm::ActorValue school)
{
  switch (school) {
    case espm::ActorValue::Alteration:
      return espm::ActorValue::AlterationPowerMod;
    case espm::ActorValue::Conjuration:
      return espm::ActorValue::ConjurationPowerMod;
    case espm::ActorValue::Destruction:
      return espm::ActorValue::DestructionPowerMod;
    case espm::ActorValue::Illusion:
      return espm::ActorValue::IllusionPowerMod;
    case espm::ActorValue::Restoration:
      return espm::ActorValue::RestorationPowerMod;
    default:
      return espm::ActorValue::None;
  }
}

// 1 + value / 100, never below 0: a value of -100 or less leaves nothing.
float PercentMult(const MpActor& actor, espm::ActorValue av)
{
  if (av == espm::ActorValue::None) {
    return 1.f;
  }
  return std::max(0.f, 1.f + 0.01f * ActorCombatValues::Get(actor, av));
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
  return GetBaseWeaponDamage() * CalcWeaponPieceMult();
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
    // THORNSWOOD PATCH (#1384, #3151): 5% more of this piece's own rating at
    // 120% condition, and a tenth less or more for crude or masterwork.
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
  float mult = std::max(
    0.f,
    ActorCombatValues::Get(aggressor, espm::ActorValue::AttackDamageMult));
  if (IsUnarmedAttack(hitData.source)) {
    return mult;
  }
  const auto weapData =
    espm::GetData<espm::WEAP>(hitData.source, espmProvider);
  if (!weapData.weapDNAM) {
    return mult;
  }
  const auto [mod, powerMod] = ModsOf(SkillOf(weapData.weapDNAM->animType));
  return mult * PercentMult(aggressor, mod) * PercentMult(aggressor, powerMod);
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
  float damage =
    incomingDamage * CalcAttackerMult() * CalcArmorDamagePenalty();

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
      // THORNSWOOD PATCH (Thornswood #8416). The caster's power in the
      // effect's school, then the target's magic resistance and the
      // resistance the effect names. See the note above SkillOf.
      float magnitude = effect.magnitude *
        PercentMult(aggressor, SchoolPowerOf(magicEffect.data.magicSkill)) *
        ResistMult(target, espm::ActorValue::MagicResist);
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
