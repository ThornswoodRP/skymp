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
           const std::vector<uint32_t>& landedKeywords)
{
  const auto effectId = spell.ToGlobalId(effect.effectFormId);
  return effect.effectItem && effect.validConditions &&
    PerkEntryPoints::LandingConditionsHold(caster, target, spell, effectId,
                                           effect.conditions,
                                           landedKeywords) &&
    EffectLands(caster, target, effectId, effect.effectItem->magnitude,
                landedKeywords);
}

bool EffectLands(const MpActor& caster, const MpActor& target,
                 uint32_t effectId, float magnitude,
                 const std::vector<uint32_t>& landedKeywords)
{
  auto& world = *caster.GetParent();
  const auto lookup = world.GetEspm().GetBrowser().LookupById(effectId);
  const auto* magic = espm::Convert<espm::MGEF>(lookup.rec);
  if (!magic) {
    return false;
  }
  const auto data = magic->GetData(world.GetEspmCache());
  if (!data.validConditions ||
      !PerkEntryPoints::LandingConditionsHold(
        caster, target, lookup, effectId, data.conditions, landedKeywords)) {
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
}
