#include "ActorCombatValues.h"

#include "EvaluateTemplate.h"
#include "MpActor.h"
#include "WorldState.h"
#include "libespm/espm.h"

#include <cctype>
#include <cmath>
#include <iterator>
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

}

namespace ActorCombatValues {

float Get(const MpActor& actor, espm::ActorValue av)
{
  float value = av == espm::ActorValue::AttackDamageMult ? 1.f : 0.f;
  if (!actor.GetParent()) {
    return value;
  }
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

}
