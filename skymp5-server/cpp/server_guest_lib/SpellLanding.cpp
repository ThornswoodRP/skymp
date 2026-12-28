#include "SpellLanding.h"

#include "MpActor.h"
#include "PerkEntryPoints.h"
#include "WorldState.h"
#include "libespm/espm.h"

namespace SpellLanding {
namespace {

// Whether the effect is one the game holds to its target's level: above its
// magnitude, it does nothing. Nor does any of them do anything to the dead.
bool IsHeldToLevel(espm::MGEF::EffectType effectType)
{
  using EffectType = espm::MGEF::EffectType;
  return effectType == EffectType::Calm ||
    effectType == EffectType::Demoralize || effectType == EffectType::Frenzy ||
    effectType == EffectType::TurnUndead || effectType == EffectType::Rally ||
    effectType == EffectType::Banish;
}

}

std::optional<HandCast> ReadHandCast(const espm::LookupResult& cast,
                                     espm::CompressedFieldsCache& cache)
{
  if (const auto* spell = espm::Convert<espm::SPEL>(cast.rec)) {
    auto data = spell->GetData(cache);
    if (!data.spellItem ||
        data.spellItem->type != espm::SPEL::SpellType::Spell) {
      return std::nullopt;
    }
    return HandCast{ data.spellItem->castType, data.spellItem->delivery,
                     std::move(data.effects) };
  }
  if (const auto* staff = espm::Convert<espm::ENCH>(cast.rec)) {
    const auto* settings = staff->GetData(cache).enchantmentItem;
    if (!settings) {
      return std::nullopt;
    }
    return HandCast{ settings->castType, settings->delivery,
                     espm::SPEL::ReadEffects(*staff, cache) };
  }
  // Thornswood #10537.
  if (const auto* scroll = espm::Convert<espm::SCRL>(cast.rec)) {
    const auto* settings = scroll->GetData(cache).spellItem;
    if (!settings) {
      return std::nullopt;
    }
    return HandCast{ settings->castType == espm::SPEL::CastType::Scroll
                       ? espm::SPEL::CastType::FireAndForget
                       : settings->castType,
                     settings->delivery,
                     espm::SPEL::ReadEffects(*scroll, cache) };
  }
  return std::nullopt;
}

bool Lands(const MpActor& caster, const MpActor& target,
           const espm::LookupResult& spell, const espm::SPEL::Effect& effect,
           const PerkEntryPoints::Landed& landed)
{
  const auto effectId = spell.ToGlobalId(effect.effectFormId);
  return effect.effectItem && effect.validConditions &&
    PerkEntryPoints::LandingConditionsHold(caster, target, spell, effectId,
                                           effect.conditions, landed) &&
    EffectLands(caster, target, effectId, effect.effectItem->magnitude,
                landed);
}

bool EffectLands(const MpActor& caster, const MpActor& target,
                 uint32_t effectId, float magnitude,
                 const PerkEntryPoints::Landed& landed)
{
  auto& world = *caster.GetParent();
  const auto lookup = world.GetEspm().GetBrowser().LookupById(effectId);
  const auto* magic = espm::Convert<espm::MGEF>(lookup.rec);
  if (!magic) {
    return false;
  }
  const auto data = magic->GetData(world.GetEspmCache());
  if (!data.validConditions ||
      !PerkEntryPoints::LandingConditionsHold(caster, target, lookup, effectId,
                                              data.conditions, landed)) {
    return false;
  }
  if (!IsHeldToLevel(data.data.effectType)) {
    return true;
  }
  const float reach = PerkEntryPoints::Apply(
    PerkEntryPoints::EntryPoint::kModSpellMagnitude, caster,
    { PerkEntryPoints::Subject::Actor(caster),
      PerkEntryPoints::Subject::Effect(effectId),
      PerkEntryPoints::Subject::Actor(target) },
    magnitude);
  const auto level = PerkEntryPoints::LevelOf(target);
  return !target.IsDead() && level && static_cast<float>(*level) <= reach;
}

std::optional<espm::SPEL::Effect> WithoutFight(
  const espm::SPEL::Effect& effect)
{
  if (!effect.effectItem || effect.effectItem->duration == 0) {
    return std::nullopt;
  }
  const auto asksForFight = [](const espm::ConditionRecord& condition) {
    const auto& ctda = condition.ctda;
    return ctda.functionIndex == espm::CTDA::kIsInCombat &&
      ctda.runOnType == espm::CTDA::RunOnTypeFlags::Subject &&
      ctda.GetOperator() == espm::CTDA::Operator::EqualTo &&
      ctda.comparisonValue == 1.f;
  };
  const bool anyOr =
    std::any_of(effect.conditions.begin(), effect.conditions.end(),
                [](const auto& condition) {
                  return (condition.ctda.operatorFlag &
                          static_cast<uint8_t>(espm::CTDA::Flags::OR)) != 0;
                });
  if (anyOr ||
      std::none_of(effect.conditions.begin(), effect.conditions.end(),
                   asksForFight)) {
    return std::nullopt;
  }
  auto without = effect;
  std::erase_if(without.conditions, asksForFight);
  return without;
}

void Note(WorldState& world, uint32_t effectId,
          PerkEntryPoints::Landed& landed)
{
  const auto keywords =
    world.GetEspm().GetBrowser().LookupById(effectId).GetGlobalKeywordIds(
      world.GetEspmCache());
  landed.effects.push_back(effectId);
  landed.keywords.insert(landed.keywords.end(), keywords.begin(),
                         keywords.end());
}
}
