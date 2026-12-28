#include "SpellWards.h"

#include "MpActor.h"
#include "PerkEntryPoints.h"
#include "SpellLanding.h"
#include "WorldState.h"
#include "libespm/espm.h"

#include <algorithm>
#include <cmath>
#include <vector>

namespace SpellWards {
namespace {
using EffectType = espm::MGEF::EffectType;
using WardClock = std::chrono::system_clock;

espm::MGEF::DATA EffectOf(WorldState& world, const espm::LookupResult& cast,
                          const espm::SPEL::Effect& effect)
{
  const auto* magic = espm::Convert<espm::MGEF>(
    world.GetEspm()
      .GetBrowser()
      .LookupById(cast.ToGlobalId(effect.effectFormId))
      .rec);
  return magic ? magic->GetData(world.GetEspmCache()).data
               : espm::MGEF::DATA{};
}

bool HoldsWard(const espm::MGEF::DATA& effect)
{
  return effect.effectType == EffectType::AccumulateMagnitude &&
    effect.primaryAV == espm::ActorValue::WardPower;
}

bool MendsWard(const espm::MGEF::DATA& effect)
{
  return effect.effectType == EffectType::ValueMod &&
    effect.primaryAV == espm::ActorValue::WardPower;
}

// Thornswood #10588. Purge Magic: harm to the ward itself, which is worth its
// magnitude against one, whatever the spell costs.
bool HarmsWard(const espm::MGEF::DATA& effect)
{
  return (effect.effectType == EffectType::ValueMod ||
          effect.effectType == EffectType::Dual) &&
    effect.primaryAV == espm::ActorValue::WardPower &&
    (effect.IsFlagSet(espm::MGEF::Flags::Hostile) ||
     effect.IsFlagSet(espm::MGEF::Flags::Detrimental));
}

// What the game asks for the spell before the caster's skill and perks: the
// number its record is given, or the sum over its effects of the effect's
// base cost times (magnitude * duration / 10) ^ 1.1, where no magnitude
// counts as 1 and no duration as 10.
float CostToCast(WorldState& world, const espm::LookupResult& cast,
                 const SpellLanding::HandCast& read)
{
  if (const auto* spell = espm::Convert<espm::SPEL>(cast.rec)) {
    const auto* settings = spell->GetData(world.GetEspmCache()).spellItem;
    if (settings &&
        (static_cast<uint32_t>(settings->flags) &
         static_cast<uint32_t>(espm::SPEL::SpellFlags::NotAutoCalculate))) {
      return static_cast<float>(settings->spellCost);
    }
  }
  float cost = 0.f;
  for (const auto& effect : read.effects) {
    if (!effect.effectItem) {
      continue;
    }
    const float magnitude = std::max(effect.effectItem->magnitude, 1.f);
    const float duration = effect.effectItem->duration == 0
      ? 10.f
      : static_cast<float>(effect.effectItem->duration);
    cost += EffectOf(world, cast, effect).baseCost *
      std::pow(magnitude * duration / 10.f, 1.1f);
  }
  return std::isfinite(cost) ? cost : 0.f;
}

float StrengthOf(const MpActor& actor, const State& wards)
{
  float strength = 0.f;
  for (size_t hand = 0; hand < wards.hands.size(); ++hand) {
    if (const auto& raised = wards.hands[hand];
        raised && actor.IsSpellStreaming(hand, raised->streamId)) {
      strength += raised->strength;
    }
  }
  return strength;
}

float SpentBy(const State& wards, WardClock::time_point now)
{
  const float seconds =
    std::chrono::duration<float>(now - wards.spentAt).count();
  return std::max(
    0.f, wards.spent - wards.comesBackPerSecond * std::max(0.f, seconds));
}

// A stream's damage is what it does in a second, and the holder's game and
// the caster's say many times a second that it still reaches the ward.
float SecondsOfStream(State& wards, uint32_t casterId, uint32_t spellId,
                      WardClock::time_point now)
{
  std::erase_if(wards.streamsMet, [&](const auto& met) {
    return now - met.second >= std::chrono::seconds(1);
  });
  const auto [met, isNew] =
    wards.streamsMet.try_emplace({ casterId, spellId }, now);
  if (isNew) {
    return 1.f;
  }
  const float seconds =
    std::chrono::duration<float>(now - met->second).count();
  met->second = now;
  return std::max(0.f, seconds);
}
}

bool IsWard(const espm::LookupResult& cast, MpActor& caster)
{
  auto& world = *caster.GetParent();
  const auto read = SpellLanding::ReadHandCast(cast, world.GetEspmCache());
  return read && read->castType == espm::SPEL::CastType::Concentration &&
    read->delivery == espm::SPEL::Delivery::Self &&
    std::any_of(read->effects.begin(), read->effects.end(),
                [&](const auto& effect) {
                  return HoldsWard(EffectOf(world, cast, effect));
                });
}

void Raise(MpActor& caster, size_t hand, uint64_t streamId,
           const espm::LookupResult& cast)
{
  auto& world = *caster.GetParent();
  const auto read = SpellLanding::ReadHandCast(cast, world.GetEspmCache());
  if (!read) {
    return;
  }
  Raised raised{ streamId, 0.f };
  float comesBack = 0.f;
  for (const auto& effect : read->effects) {
    const auto data = EffectOf(world, cast, effect);
    const bool holds = HoldsWard(data);
    if ((!holds && !MendsWard(data)) ||
        !SpellLanding::Lands(caster, caster, cast, effect, {})) {
      continue;
    }
    const float magnitude = PerkEntryPoints::Apply(
      PerkEntryPoints::EntryPoint::kModSpellMagnitude, caster,
      { PerkEntryPoints::Subject::Actor(caster),
        PerkEntryPoints::Subject::Effect(
          cast.ToGlobalId(effect.effectFormId)),
        PerkEntryPoints::Subject::Actor(caster) },
      effect.effectItem->magnitude);
    if (std::isfinite(magnitude) && magnitude > 0.f) {
      (holds ? raised.strength : comesBack) += magnitude;
    }
  }
  if (raised.strength <= 0.f) {
    return;
  }
  auto& wards = caster.EditSpellWards();
  const auto now = world.GetTimerNow();
  // Skyrim's own ward names no speed. It is whole each time it is raised.
  wards.spent = comesBack > 0.f ? SpentBy(wards, now) : 0.f;
  wards.spentAt = now;
  wards.comesBackPerSecond = comesBack;
  wards.hands.at(hand) = raised;
}

float PowerOf(MpActor& actor)
{
  const auto& wards = actor.EditSpellWards();
  return std::max(0.f,
                  StrengthOf(actor, wards) -
                    SpentBy(wards, actor.GetParent()->GetTimerNow()));
}

std::optional<Met> Meet(MpActor& caster, MpActor& holder, uint32_t spellId,
                        float damage)
{
  auto& world = *holder.GetParent();
  const float power = PowerOf(holder);
  if (power <= 0.f || holder.IsDead() || !caster.CanHarm(holder)) {
    return std::nullopt;
  }
  const auto cast = world.GetEspm().GetBrowser().LookupById(spellId);
  const auto read = SpellLanding::ReadHandCast(cast, world.GetEspmCache());
  if (!read) {
    return std::nullopt;
  }
  const bool harms = damage > 0.f ||
    std::any_of(read->effects.begin(), read->effects.end(),
                [&](const auto& effect) {
                  return EffectOf(world, cast, effect)
                    .IsFlagSet(espm::MGEF::Flags::Hostile);
                });
  if (!harms) {
    return std::nullopt;
  }

  auto& wards = holder.EditSpellWards();
  const auto now = world.GetTimerNow();
  float weight = damage > 0.f ? damage : CostToCast(world, cast, *read);
  for (const auto& effect : read->effects) {
    if (effect.effectItem && HarmsWard(EffectOf(world, cast, effect))) {
      weight += effect.effectItem->magnitude;
    }
  }
  if (read->castType == espm::SPEL::CastType::Concentration) {
    weight *= SecondsOfStream(wards, caster.GetFormId(), spellId, now);
  }
  if (weight >= power) {
    wards = {};
    return Met{ power, 0.f, damage > 0.f ? weight - power : 0.f };
  }
  wards.spent = SpentBy(wards, now) + weight;
  wards.spentAt = now;
  return Met{ weight, power - weight, 0.f };
}

}
