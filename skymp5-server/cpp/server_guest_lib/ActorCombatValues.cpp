#include "ActorCombatValues.h"

#include "EvaluateTemplate.h"
#include "MpActor.h"
#include "WorldState.h"
#include "libespm/espm.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <iterator>
#include <optional>
#include <stdexcept>

namespace {

// In espm::ActorValue's order, from Aggression (0) to ReflectDamage.
constexpr const char* kNames[] = {
  "Aggression",
  "Confidence",
  "Energy",
  "Morality",
  "Mood",
  "Assistance",
  "OneHanded",
  "TwoHanded",
  "Marksman",
  "Block",
  "Smithing",
  "HeavyArmor",
  "LightArmor",
  "Pickpocket",
  "Lockpicking",
  "Sneak",
  "Alchemy",
  "Speechcraft",
  "Alteration",
  "Conjuration",
  "Destruction",
  "Illusion",
  "Restoration",
  "Enchanting",
  "Health",
  "Magicka",
  "Stamina",
  "HealRate",
  "MagickaRate",
  "StaminaRate",
  "SpeedMult",
  "InventoryWeight",
  "CarryWeight",
  "CritChance",
  "MeleeDamage",
  "UnarmedDamage",
  "Mass",
  "VoicePoints",
  "VoiceRate",
  "DamageResist",
  "PoisonResist",
  "FireResist",
  "ElectricResist",
  "FrostResist",
  "MagicResist",
  "DiseaseResist",
  "PerceptionCondition",
  "EnduranceCondition",
  "LeftAttackCondition",
  "RightAttackCondition",
  "LeftMobilityCondition",
  "RightMobilityCondition",
  "BrainCondition",
  "Paralysis",
  "Invisibility",
  "NightEye",
  "DetectLifeRange",
  "WaterBreathing",
  "WaterWalking",
  "IgnoreCrippledLimbs",
  "Fame",
  "Infamy",
  "JumpingBonus",
  "WardPower",
  "RightItemCharge_or_EquippedItemCharge",
  "ArmorPerks",
  "ShieldPerks",
  "WardDeflection",
  "Variable01",
  "Variable02",
  "Variable03",
  "Variable04",
  "Variable05",
  "Variable06",
  "Variable07",
  "Variable08",
  "Variable09",
  "Variable10",
  "BowSpeedBonus",
  "FavorActive",
  "FavorsPerDay",
  "FavorsPerDayTimer",
  "LeftItemCharge_or_EquippedStaffCharge",
  "AbsorbChance",
  "Blindness",
  "WeaponSpeedMult",
  "ShoutRecoveryMult",
  "BowStaggerBonus",
  "Telekinesis",
  "FavorPointsBonus",
  "LastBribedIntimidated",
  "LastFlattered",
  "MovementNoiseMult",
  "BypassVendorStolenCheck",
  "BypassVendorKeywordCheck",
  "WaitingForPlayer",
  "OneHandedMod",
  "TwoHandedMod",
  "MarksmanMod",
  "BlockMod",
  "SmithingMod",
  "HeavyArmorMod",
  "LightArmorMod",
  "PickPocketMod",
  "LockpickingMod",
  "SneakMod",
  "AlchemyMod",
  "SpeechcraftMod",
  "AlterationMod",
  "ConjurationMod",
  "DestructionMod",
  "IllusionMod",
  "RestorationMod",
  "EnchantingMod",
  "OneHandedSkillAdvance",
  "TwoHandedSkillAdvance",
  "MarksmanSkillAdvance",
  "BlockSkillAdvance",
  "SmithingSkillAdvance",
  "HeavyArmorSkillAdvance",
  "LightArmorSkillAdvance",
  "PickPocketSkillAdvance",
  "LockpickingSkillAdvance",
  "SneakSkillAdvance",
  "AlchemySkillAdvance",
  "SpeechcraftSkillAdvance",
  "AlterationSkillAdvance",
  "ConjurationSkillAdvance",
  "DestructionSkillAdvance",
  "IllusionSkillAdvance",
  "RestorationSkillAdvance",
  "EnchantingSkillAdvance",
  "LeftWeaponSpeedMult",
  "DragonSouls",
  "CombatHealthRegenMult",
  "OneHandedPowerMod",
  "TwoHandedPowerMod",
  "MarksmanPowerMod",
  "BlockPowerMod",
  "SmithingPowerMod",
  "HeavyArmorPowerMod",
  "LightArmorPowerMod",
  "PickPocketPowerMod",
  "LockpickingPowerMod",
  "SneakPowerMod",
  "AlchemyPowerMod",
  "SpeechcraftPowerMod",
  "AlterationPowerMod",
  "ConjurationPowerMod",
  "DestructionPowerMod",
  "IllusionPowerMod",
  "RestorationPowerMod",
  "EnchantingPowerMod",
  "DragonRend",
  "AttackDamageMult",
  "HealRateMult_or_CombatHealthRegenMultMod",
  "MagickaRateMult_or_CombatHealthRegenMultPowerMod",
  "StaminaRateMult",
  "WerewolfPerks",
  "VampirePerks",
  "GrabActorOffset",
  "Grabbed",
  "DEPRECATED05",
  "ReflectDamage"
};
static_assert(std::size(kNames) ==
              static_cast<size_t>(espm::ActorValue::ReflectDamage) + 1);

struct Alias
{
  const char* name;
  espm::ActorValue av;
};

// The halves of the two-named values, and the names the client and Papyrus
// give the item charges.
constexpr Alias kAliases[] = {
  { "HealRateMult",
    espm::ActorValue::HealRateMult_or_CombatHealthRegenMultMod },
  { "CombatHealthRegenMultMod",
    espm::ActorValue::HealRateMult_or_CombatHealthRegenMultMod },
  { "MagickaRateMult",
    espm::ActorValue::MagickaRateMult_or_CombatHealthRegenMultPowerMod },
  { "CombatHealthRegenMultPowerMod",
    espm::ActorValue::MagickaRateMult_or_CombatHealthRegenMultPowerMod },
  { "RightItemCharge",
    espm::ActorValue::RightItemCharge_or_EquippedItemCharge },
  { "EquippedItemCharge",
    espm::ActorValue::RightItemCharge_or_EquippedItemCharge },
  { "LeftItemCharge",
    espm::ActorValue::LeftItemCharge_or_EquippedStaffCharge },
  { "EquippedStaffCharge",
    espm::ActorValue::LeftItemCharge_or_EquippedStaffCharge },
};

bool SameName(std::string_view a, std::string_view b)
{
  if (a.size() != b.size()) {
    return false;
  }
  for (size_t i = 0; i < a.size(); ++i) {
    if (std::tolower(static_cast<unsigned char>(a[i])) !=
        std::tolower(static_cast<unsigned char>(b[i]))) {
      return false;
    }
  }
  return true;
}

// What a list of effects adds to av. See the header.
float SumEffects(WorldState* worldState,
                 const std::vector<espm::Effects::Effect>& effects,
                 espm::ActorValue av)
{
  float sum = 0.f;
  for (const auto& effect : effects) {
    if (effect.effectId == 0) {
      continue;
    }
    const auto data =
      espm::GetData<espm::MGEF>(effect.effectId, worldState).data;
    if (data.primaryAV != av) {
      continue;
    }
    if (data.effectType != espm::MGEF::EffectType::ValueMod &&
        data.effectType != espm::MGEF::EffectType::PeakValueMod) {
      continue;
    }
    sum += data.IsFlagSet(espm::MGEF::Flags::Detrimental) ? -effect.magnitude
                                                          : effect.magnitude;
  }
  return sum;
}

// The abilities among a spell list, whose ids are in owner's numbering. A
// leveled spell list (LVSP) or a missing record is no ability.
float SumAbilities(WorldState* worldState, const espm::LookupResult& owner,
                   const std::set<uint32_t>& spells, espm::ActorValue av)
{
  auto& browser = worldState->GetEspm().GetBrowser();
  auto& cache = worldState->GetEspmCache();
  float sum = 0.f;
  for (const uint32_t raw : spells) {
    const auto spell = browser.LookupById(owner.ToGlobalId(raw));
    const auto spel = espm::Convert<espm::SPEL>(spell.rec);
    if (!spel) {
      continue;
    }
    const auto data = spel->GetData(cache);
    if (!data.spellItem ||
        data.spellItem->type != espm::SPEL::SpellType::Ability) {
      continue;
    }
    sum += SumEffects(worldState, spell.GetGlobalEffects(cache), av);
  }
  return sum;
}

float FromRace(const MpActor& actor, espm::ActorValue av)
{
  WorldState* worldState = actor.GetParent();
  const uint32_t raceId = actor.GetRaceId();
  const auto race = worldState->GetEspm().GetBrowser().LookupById(raceId);
  const auto raceRecord = espm::Convert<espm::RACE>(race.rec);
  if (!raceRecord) {
    return 0.f;
  }
  return SumAbilities(worldState, race,
                      raceRecord->GetData(worldState->GetEspmCache()).spells,
                      av);
}

// The base record's own spell list, through its templates the way the game
// takes it (Use Spell List). A chain that cannot be followed gives none: the
// actor has no spell list the server can read.
float FromBaseRecord(const MpActor& actor, espm::ActorValue av)
{
  WorldState* worldState = actor.GetParent();
  std::string error;
  const auto sum = EvaluateTemplateNoThrow<espm::NPC_::UseSpelllist>(
    worldState, actor.GetBaseId(), actor.GetTemplateChain(),
    [&](const auto& npcLookupResult, const auto& npcData) {
      return SumAbilities(worldState, npcLookupResult, npcData.spells, av);
    },
    &error);
  return sum.value_or(0.f);
}

// The constant effects of the enchantments on worn armour. A weapon's
// enchantment lands on what it hits and is not the wielder's.
float FromWornEnchantments(const MpActor& actor, espm::ActorValue av)
{
  WorldState* worldState = actor.GetParent();
  auto& browser = worldState->GetEspm().GetBrowser();
  auto& cache = worldState->GetEspmCache();
  float sum = 0.f;
  for (const auto& entry : actor.GetEquipment().inv.entries) {
    if (entry.GetWorn() == Inventory::Worn::None) {
      continue;
    }
    const auto piece = browser.LookupById(entry.baseId);
    const auto armor = espm::Convert<espm::ARMO>(piece.rec);
    if (!armor) {
      continue;
    }
    if (entry.madeEnchantment) {
      if (entry.madeEnchantment->weapon) {
        continue;
      }
      std::vector<espm::Effects::Effect> effects;
      for (const auto& made : entry.madeEnchantment->effects) {
        espm::Effects::Effect effect;
        effect.effectId = made.effectId;
        effect.magnitude = made.magnitude;
        effect.areaOfEffect = made.area;
        effect.duration = made.duration;
        effects.push_back(effect);
      }
      sum += SumEffects(worldState, effects, av);
      continue;
    }
    const uint32_t enchantmentId = armor->GetData(cache).enchantmentFormId;
    if (!enchantmentId) {
      continue;
    }
    const auto enchantment =
      browser.LookupById(piece.ToGlobalId(enchantmentId));
    if (!enchantment.rec || enchantment.rec->GetType() != "ENCH") {
      continue;
    }
    sum += SumEffects(worldState, enchantment.GetGlobalEffects(cache), av);
  }
  return sum;
}

// How many points a race starts higher in a skill (its RACE DATA skill
// boosts), or 0.
float RaceBoost(WorldState* worldState, uint32_t raceId, espm::ActorValue av)
{
  const auto race = worldState->GetEspm().GetBrowser().LookupById(raceId);
  const auto record = espm::Convert<espm::RACE>(race.rec);
  if (!record) {
    return 0.f;
  }
  float boost = 0.f;
  for (const auto& skill :
       record->GetData(worldState->GetEspmCache()).skillBoosts) {
    if (skill.actorValue == static_cast<int32_t>(av)) {
      boost += static_cast<float>(skill.boost);
    }
  }
  return boost;
}

// THORNSWOOD PATCH (Thornswood #8432). A skill's level, from the base
// record's DNAM (its value and offset), through its templates the way the
// game takes them (Use Stats). The Creation Kit works the values out with
// the record's own race, so an actor of another race, which only a person's
// own look gives, has the record's race's boost taken off and its own put
// on: a Breton person's One-Handed is the Player record's 20 less the Nord's
// 5, 15, and the record's Nord-only Two-Handed 25 is 15. That is the start a
// new character has in the game, and a person keeps it, because the client
// turns the game's skill experience off (skymp5-client
// DisableSkillAdvanceService) and the starting save is level 1.
float BaseSkill(const MpActor& actor, espm::ActorValue av)
{
  using Npc = espm::NPC_::Data;
  const int32_t index = static_cast<int32_t>(av) - Npc::kFirstSkill;
  if (index < 0 || index >= static_cast<int32_t>(Npc::kSkillCount)) {
    return 0.f;
  }
  WorldState* worldState = actor.GetParent();
  struct Stats
  {
    float value = 0.f;
    uint32_t race = 0;
  };
  const auto stats = EvaluateTemplateNoThrow<espm::NPC_::UseStats>(
    worldState, actor.GetBaseId(), actor.GetTemplateChain(),
    [&](const auto& npcLookupResult,
        const auto& npcData) -> std::optional<Stats> {
      if (!npcData.hasSkills) {
        return std::nullopt;
      }
      Stats result;
      result.value = static_cast<float>(npcData.skillValues[index]) +
        static_cast<float>(npcData.skillOffsets[index]);
      result.race =
        npcData.race ? npcLookupResult.ToGlobalId(npcData.race) : 0;
      return result;
    },
    nullptr);
  if (!stats || !*stats) {
    return 0.f;
  }
  float value = (*stats)->value;
  const uint32_t race = actor.GetRaceId();
  if ((*stats)->race && race && race != (*stats)->race) {
    value += RaceBoost(worldState, race, av) -
      RaceBoost(worldState, (*stats)->race, av);
  }
  return value;
}
}

namespace ActorCombatValues {

float Get(const MpActor& actor, espm::ActorValue av)
{
  float value = av == espm::ActorValue::AttackDamageMult ? 1.f : 0.f;
  if (!actor.GetParent()) {
    return value;
  }
  value += BaseSkill(actor, av);
  value += FromRace(actor, av);
  value += FromBaseRecord(actor, av);
  value += FromWornEnchantments(actor, av);
  value += actor.GetHeldValueDelta(av);
  const auto& adds = actor.GetGamemodeValueAdds();
  if (auto it = adds.find(av); it != adds.end()) {
    value += it->second;
  }
  return value;
}

float CastCostMult(const MpActor& caster, espm::ActorValue school)
{
  if (school < espm::ActorValue::Alteration ||
      school > espm::ActorValue::Restoration) {
    return 1.f;
  }
  // The five schools stand in the same order in both rows of values.
  const auto cheaper = static_cast<espm::ActorValue>(
    static_cast<int32_t>(espm::ActorValue::AlterationMod) +
    static_cast<int32_t>(school) -
    static_cast<int32_t>(espm::ActorValue::Alteration));
  const float skill = std::clamp(Get(caster, school), 0.f, 400.f);
  return (1.f - std::pow(skill / 400.f, 0.65f)) *
    std::max(0.f, 1.f - Get(caster, cheaper) * 0.01f);
}

std::optional<espm::ActorValue> FromName(std::string_view name)
{
  for (size_t i = 0; i < std::size(kNames); ++i) {
    if (SameName(name, kNames[i])) {
      return static_cast<espm::ActorValue>(i);
    }
  }
  for (const auto& alias : kAliases) {
    if (SameName(name, alias.name)) {
      return alias.av;
    }
  }
  return std::nullopt;
}

std::string_view NameOf(espm::ActorValue av)
{
  const auto i = static_cast<int32_t>(av);
  if (i < 0 || static_cast<size_t>(i) >= std::size(kNames)) {
    return {};
  }
  return kNames[i];
}

std::map<espm::ActorValue, float> AddsFromNames(
  const std::vector<std::pair<std::string, double>>& named)
{
  std::map<espm::ActorValue, float> adds;
  std::string refused;
  for (const auto& [name, number] : named) {
    const auto av = FromName(name);
    if (!av || !std::isfinite(number)) {
      refused += (refused.empty() ? "" : ", ") + name;
      continue;
    }
    if (number != 0) {
      adds[*av] += static_cast<float>(number);
    }
  }
  if (!refused.empty()) {
    throw std::runtime_error(
      "valueAdds: not a value the engine has, or not a finite number: " +
      refused);
  }
  for (auto it = adds.begin(); it != adds.end();) {
    it = it->second == 0.f ? adds.erase(it) : std::next(it);
  }
  return adds;
}

std::vector<espm::RACE::Data::Attack> RaceAttacks(WorldState& worldState,
                                                  uint32_t raceId)
{
  auto& browser = worldState.GetEspm().GetBrowser();
  auto& cache = worldState.GetEspmCache();
  const auto lookup = browser.LookupById(raceId);
  const auto race = espm::Convert<espm::RACE>(lookup.rec);
  if (!race) {
    return {};
  }
  // The attack types are local to the file of the record that lists them.
  auto attacksOf = [&](const espm::LookupResult& from, const espm::RACE& of) {
    auto attacks = of.GetData(cache).attacks;
    for (auto& attack : attacks) {
      if (attack.attackType) {
        attack.attackType = from.ToGlobalId(attack.attackType);
      }
    }
    return attacks;
  };
  const auto data = race->GetData(cache);
  if (data.attacks.empty() && data.attackRace) {
    const auto attackLookup =
      browser.LookupById(lookup.ToGlobalId(data.attackRace));
    const auto attackRace = espm::Convert<espm::RACE>(attackLookup.rec);
    if (!attackRace) {
      return {};
    }
    return attacksOf(attackLookup, *attackRace);
  }
  return attacksOf(lookup, *race);
}

std::optional<espm::RACE::Data::Attack> AttackOf(const MpActor& aggressor,
                                                 const HitData& hit)
{
  WorldState* worldState = aggressor.GetParent();
  if (!hit.attackEvent || hit.attackEvent->empty() || !worldState ||
      !worldState->HasEspm() || IsBowOrCrossbowShot(*worldState, hit)) {
    return std::nullopt;
  }
  const auto& named = *hit.attackEvent;
  for (auto& attack : RaceAttacks(*worldState, aggressor.GetRaceId())) {
    if (attack.event.size() != named.size() ||
        !std::equal(attack.event.begin(), attack.event.end(), named.begin(),
                    [](unsigned char a, unsigned char b) {
                      return std::tolower(a) == std::tolower(b);
                    })) {
      continue;
    }
    using Race = espm::RACE::Data;
    const bool bash = (attack.flags & Race::kAttackBash) != 0;
    const bool power = (attack.flags & Race::kAttackPower) != 0;
    if (bash != hit.isBashAttack || power != hit.isPowerAttack) {
      return std::nullopt;
    }
    return attack;
  }
  return std::nullopt;
}

bool AttackSwingsHand(const espm::RACE::Data::Attack& attack, size_t hand)
{
  std::string event = attack.event;
  std::transform(event.begin(), event.end(), event.begin(),
                 [](unsigned char c) { return std::tolower(c); });
  if (event.find("dualwield") != std::string::npos) {
    return true;
  }
  const bool left = (attack.flags & espm::RACE::Data::kAttackLeft) != 0;
  return hand == (left ? 0 : 1);
}

bool IsBowOrCrossbowShot(WorldState& worldState, const HitData& hit)
{
  if (hit.isBashAttack || !worldState.HasEspm()) {
    return false;
  }
  const auto weapon = espm::Convert<espm::WEAP>(
    worldState.GetEspm().GetBrowser().LookupById(hit.source).rec);
  if (!weapon) {
    return false;
  }
  const auto dnam = weapon->GetData(worldState.GetEspmCache()).weapDNAM;
  return dnam &&
    (dnam->animType == espm::WEAP::AnimType::Bow ||
     dnam->animType == espm::WEAP::AnimType::Crossbow);
}

espm::LookupResult ShotAmmo(const MpActor& aggressor, const HitData& hit)
{
  WorldState* worldState = aggressor.GetParent();
  if (!worldState || !IsBowOrCrossbowShot(*worldState, hit)) {
    return {};
  }
  auto& browser = worldState->GetEspm().GetBrowser();
  const auto& equipment = aggressor.GetEquipment();
  for (const auto& entry : equipment.inv.entries) {
    if (entry.GetWorn() == Inventory::Worn::None) {
      continue;
    }
    auto lookup = browser.LookupById(entry.baseId);
    if (lookup.rec && lookup.rec->GetType() == espm::AMMO::kType) {
      return lookup;
    }
  }
  return {};
}

float ReferenceScale(const MpActor& actor)
{
  WorldState* worldState = actor.GetParent();
  if (!worldState || !worldState->HasEspm()) {
    return 1.f;
  }
  // A reference the plugins place keeps its record's scale; one the server
  // makes (a person, a spawned NPC) has none.
  const auto placed = espm::Convert<espm::ACHR>(
    worldState->GetEspm().GetBrowser().LookupById(actor.GetFormId()).rec);
  return placed ? placed->GetData(worldState->GetEspmCache()).scale : 1.f;
}

namespace {
struct Body
{
  bool isFemale = false;
  float height = 1.f;
};

std::optional<Body> BaseBody(WorldState* worldState, const MpActor& actor)
{
  return EvaluateTemplateNoThrow<espm::NPC_::UseTraits>(
    worldState, actor.GetBaseId(), actor.GetTemplateChain(),
    [](const auto&, const auto& npcData) {
      return Body{ npcData.isFemale, npcData.height };
    },
    nullptr);
}
}

bool IsFemale(const MpActor& actor)
{
  if (const auto appearance = actor.GetAppearance()) {
    return appearance->isFemale;
  }
  WorldState* worldState = actor.GetParent();
  if (!worldState || !worldState->HasEspm()) {
    return false;
  }
  const auto body = BaseBody(worldState, actor);
  return body ? body->isFemale : false;
}

std::string BehaviorGraph(const MpActor& actor)
{
  WorldState* worldState = actor.GetParent();
  if (!worldState || !worldState->HasEspm()) {
    return {};
  }
  const auto race = espm::Convert<espm::RACE>(
    worldState->GetEspm().GetBrowser().LookupById(actor.GetRaceId()).rec);
  if (!race) {
    return {};
  }
  const auto data = race->GetData(worldState->GetEspmCache());
  if (IsFemale(actor) && !data.femaleBehaviorGraph.empty()) {
    return data.femaleBehaviorGraph;
  }
  return data.maleBehaviorGraph;
}

float Scale(const MpActor& actor)
{
  WorldState* worldState = actor.GetParent();
  if (!worldState || !worldState->HasEspm()) {
    return 1.f;
  }
  auto& browser = worldState->GetEspm().GetBrowser();
  auto& cache = worldState->GetEspmCache();

  const auto body = BaseBody(worldState, actor);
  const bool isFemale = IsFemale(actor);
  const float height = body ? body->height : 1.f;

  float raceHeight = 1.f;
  if (const auto race = espm::Convert<espm::RACE>(
        browser.LookupById(actor.GetRaceId()).rec)) {
    const auto data = race->GetData(cache);
    raceHeight = isFemale ? data.femaleHeight : data.maleHeight;
  }

  return ReferenceScale(actor) * raceHeight * height;
}

}
