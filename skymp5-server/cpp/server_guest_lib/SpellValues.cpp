#include "SpellValues.h"

#include "Explosions.h"
#include "HitMods.h"
#include "MagicEffectScripts.h"
#include "MpActor.h"
#include "PerkEntryPoints.h"
#include "SpellEffects.h"
#include "SpellHolds.h"
#include "SpellLanding.h"
#include "WorldState.h"
#include "formulas/TES5DamageFormula.h"
#include "gamemode_events/SpellHealedEvent.h"
#include "libespm/espm.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>
#include <map>
#include <optional>
#include <vector>

namespace SpellValues {
namespace {
using EffectType = espm::MGEF::EffectType;
using Flags = espm::MGEF::Flags;

bool IsHarmful(const espm::MGEF::DATA& effect)
{
  return effect.IsFlagSet(Flags::Hostile) ||
    effect.IsFlagSet(Flags::Detrimental);
}

bool IsPool(espm::ActorValue av)
{
  return av == espm::ActorValue::Health || av == espm::ActorValue::Magicka ||
    av == espm::ActorValue::Stamina;
}

// Whether the target's own game takes the value away, and says so in its next
// vitals: a person's does, as the effect lands on them there too. Taking it
// here as well would take it twice. What an effect holds for its time and
// gives back is kept here all the same, since it moves the maximum.
bool TakenByOwnGame(const MpActor& target, const espm::MGEF::DATA& effect)
{
  return target.GetUserId() != Networking::InvalidUserId &&
    IsPool(effect.primaryAV) && effect.IsFlagSet(Flags::Detrimental) &&
    !effect.IsFlagSet(Flags::Recover);
}

float SecondsOf(const espm::Effects::Effect& landed)
{
  return static_cast<float>(std::max<uint32_t>(landed.duration, 1));
}

// The health an effect gives back over its time, no more than is missing.
float HealthGiven(MpActor& target, const espm::MGEF::DATA& effect,
                  const espm::Effects::Effect& landed)
{
  if (IsHarmful(effect) || effect.primaryAV != espm::ActorValue::Health ||
      effect.IsFlagSet(Flags::Recover) || target.IsRisen()) {
    return 0.f;
  }
  const float missing = (1.f - target.GetActorValues().healthPercentage) *
    target.GetMaximumValues().health;
  return std::clamp(landed.magnitude * SecondsOf(landed), 0.f,
                    std::max(0.f, missing));
}

void SayHealed(MpActor& caster, MpActor& target, uint32_t spellId,
               float healed)
{
  if (healed > 0.f) {
    SpellHealedEvent(target.GetFormId(), caster.GetFormId(), spellId, healed)
      .Fire(caster.GetParent());
  }
}

std::vector<uint32_t> KeywordsOf(WorldState& world, uint32_t effectId)
{
  return world.GetEspm().GetBrowser().LookupById(effectId).GetGlobalKeywordIds(
    world.GetEspmCache());
}

// Which of a self-cast spell's effects this asks for.
enum class Share
{
  OwnAndOthers,
  Own,
  Others,
};

void LandOnSelfAndAround(MpActor& caster, const espm::LookupResult& cast,
                         const std::vector<espm::SPEL::Effect>& effects,
                         float durationMult, Share share, bool streamed)
{
  auto& world = *caster.GetParent();
  // Held: a heal burns somebody who rose, and may take them out of the world.
  const auto casterForm = world.LookupFormById(caster.GetFormId());
  const auto runtime = caster.GetRuntimeIdentity();
  const auto casterHere = [&, casterId = caster.GetFormId()] {
    return world.LookupFormById(casterId) == casterForm &&
      static_cast<MpActor&>(*casterForm).HasRuntimeIdentity(runtime);
  };
  std::map<uint32_t, PerkEntryPoints::Landed> landed;

  const auto landOn = [&](MpActor& target, const espm::SPEL::Effect& effect) {
    auto& before = landed[target.GetFormId()];
    if (const auto waits = SpellLanding::WithoutFight(effect); waits &&
        &target == &caster &&
        SpellLanding::Lands(caster, target, cast, *waits, before)) {
      const auto& item = *effect.effectItem;
      world.GetMagicEffectScripts().KeepForFights(
        target.GetFormId(), cast.ToGlobalId(cast.rec->GetId()),
        { cast.ToGlobalId(effect.effectFormId), item.magnitude,
          item.areaOfEffect, SpellEffects::SecondsOf(item, durationMult) });
    }
    if (!SpellLanding::Lands(caster, target, cast, effect, before)) {
      return;
    }
    const auto effectId = cast.ToGlobalId(effect.effectFormId);
    SpellLanding::Note(world, effectId, before);
    SpellEffects::Cast how;
    how.spellId = cast.ToGlobalId(cast.rec->GetId());
    how.durationMult = durationMult;
    how.streamed = streamed;
    how.bothStillHere = [&, targetId = target.GetFormId(),
                         targetForm =
                           world.LookupFormById(target.GetFormId())] {
      return casterHere() && world.LookupFormById(targetId) == targetForm;
    };
    static_cast<void>(
      SpellEffects::Land(caster, target, how, effectId, *effect.effectItem));
  };

  for (const auto& effect : effects) {
    const auto* item = effect.effectItem;
    const auto* magic = espm::Convert<espm::MGEF>(
      world.GetEspm()
        .GetBrowser()
        .LookupById(cast.ToGlobalId(effect.effectFormId))
        .rec);
    if (!item || !magic) {
      continue;
    }
    if (item->areaOfEffect == 0) {
      if (share != Share::Others) {
        landOn(caster, effect);
      }
    } else if (const auto data = magic->GetData(world.GetEspmCache()).data;
               share != Share::Own && !data.IsFlagSet(Flags::Hostile)) {
      // Thornswood #10534. Harmony is for whoever the caster is fighting; a
      // heal, an armour spell or Cloak Other is for everybody else.
      const auto kind = SpellHolds::KindOf(data);
      const bool forEnemiesToo = kind && SpellHolds::IsForEnemiesToo(*kind);
      // The caster is not among them: such a spell gives its caster an
      // effect of its own beside it (Grand Healing, Mara's Embrace).
      for (const auto id :
           Explosions::ActorsWithin(caster, item->areaOfEffect)) {
        const auto form = world.LookupFormById(id);
        const auto actor = form ? form->AsActor() : nullptr;
        if (!actor || actor == &caster || actor->IsDead() ||
            (!forEnemiesToo && PerkEntryPoints::IsFighting(*actor, caster))) {
          continue;
        }
        landOn(*actor, effect);
        if (!casterHere()) {
          return;
        }
      }
    }
    if (!casterHere()) {
      return;
    }
  }
}

void QueueStreamSecond(WorldState& world, uint32_t casterId, size_t hand,
                       uint64_t streamId, uint32_t spellId)
{
  world.SetEffectTimer(std::chrono::seconds(1))
    .Then([&world, casterId, hand, streamId, spellId](Viet::Void) {
      const auto form = world.LookupFormByIdNoLoad(casterId);
      const auto caster = form ? form->AsActor() : nullptr;
      if (!caster || caster->IsDead() ||
          !caster->IsSpellStreaming(hand, streamId)) {
        return;
      }
      const auto cast = world.GetEspm().GetBrowser().LookupById(spellId);
      if (const auto read =
            SpellLanding::ReadHandCast(cast, world.GetEspmCache())) {
        LandOnSelfAndAround(*caster, cast, read->effects, 1.f, Share::Others,
                            true);
      }
      QueueStreamSecond(world, casterId, hand, streamId, spellId);
    });
}
}

bool ChangesValue(const espm::MGEF::DATA& effect)
{
  switch (effect.effectType) {
    case EffectType::CureDisease:
      return true;
    case EffectType::Absorb:
      return IsPool(effect.primaryAV);
    case EffectType::ValueMod:
    case EffectType::PeakValueMod:
      return effect.primaryAV != espm::ActorValue::None &&
        !(effect.primaryAV == espm::ActorValue::Health && IsHarmful(effect));
    default:
      return false;
  }
}

bool IsRestorationRefused(const MpActor& caster)
{
  const auto& adds = caster.GetGamemodeValueAdds();
  const auto strain = adds.find(espm::ActorValue::RestorationMod);
  // College strain contributes -1,000,000 to the combined actor value.
  // Fortify bonuses such as Font of Magic still contribute to that total.
  constexpr float kRefusalCeiling = -990000.f;
  return strain != adds.end() && strain->second <= kRefusalCeiling;
}

void Land(MpActor& caster, MpActor& target, uint32_t spellId,
          uint32_t effectId, const espm::SPEL::EFIT& item, float durationMult,
          PersonsGame personsGame)
{
  auto& world = *caster.GetParent();
  const auto effect = espm::GetData<espm::MGEF>(effectId, &world).data;
  if (!ChangesValue(effect) || target.IsDead()) {
    return;
  }
  const bool harmful = IsHarmful(effect);
  if (harmful && &target != &caster && !caster.CanHarm(target)) {
    return;
  }
  if (!harmful && effect.primaryAV == espm::ActorValue::Health &&
      effect.magicSkill == espm::ActorValue::Restoration &&
      IsRestorationRefused(caster)) {
    return;
  }

  espm::Effects::Effect landed;
  landed.effectId = effectId;
  landed.areaOfEffect = item.areaOfEffect;
  landed.duration = static_cast<uint32_t>(std::clamp(
    std::round(static_cast<double>(item.duration) * durationMult), 0.0,
    static_cast<double>(std::numeric_limits<uint32_t>::max())));
  if (effect.effectType == EffectType::CureDisease) {
    target.ApplyMagicEffect(landed);
    return;
  }

  landed.magnitude = PerkEntryPoints::Apply(
    PerkEntryPoints::EntryPoint::kModSpellMagnitude, caster,
    { PerkEntryPoints::Subject::Actor(caster),
      PerkEntryPoints::Subject::Effect(effectId),
      PerkEntryPoints::Subject::Actor(target) },
    item.magnitude);
  if (harmful && &target != &caster) {
    landed.magnitude *=
      TES5DamageFormula::ResistanceMult(target, effect.resistValue);
  }
  if (!std::isfinite(landed.magnitude) || landed.magnitude <= 0.f) {
    return;
  }
  // Thornswood #9823. Stoneskin.
  if (!harmful && effect.magicSkill == espm::ActorValue::Alteration &&
      effect.primaryAV == espm::ActorValue::DamageResist) {
    landed.magnitude += HitMods::Of(caster, HitMods::kArmourSpellAdd, 0.f);
  }

  if (effect.effectType == EffectType::Absorb) {
    // What it takes from the target's health is its damage, dealt at the
    // hit; its caster gets as much. One that harms nobody goes the other way
    // (Blood Gift): the target gets it, and the caster's own game pays.
    MpActor& gains = harmful ? caster : target;
    const float seconds = SecondsOf(landed);
    if (harmful && effect.primaryAV != espm::ActorValue::Health &&
        (personsGame == PersonsGame::LeavesIt ||
         target.GetUserId() == Networking::InvalidUserId)) {
      target.DamageActorValue(effect.primaryAV, landed.magnitude * seconds);
    }
    const float healed = &target == &caster || harmful
      ? 0.f
      : HealthGiven(target, effect, landed);
    gains.RestoreActorValue(effect.primaryAV, landed.magnitude * seconds);
    SayHealed(caster, target, spellId, healed);
    return;
  }

  if (personsGame == PersonsGame::TakesIt && TakenByOwnGame(target, effect)) {
    return;
  }
  // Two spells of one kind on one value don't add up: the later one takes
  // the earlier one's place (Stoneflesh over Oakflesh).
  target.EndHeldValueChangesLike(effect.primaryAV,
                                 effect.IsFlagSet(Flags::Detrimental),
                                 effectId, KeywordsOf(world, effectId));

  const bool atOnce = landed.duration == 0 &&
    effect.effectType == EffectType::ValueMod &&
    !effect.IsFlagSet(Flags::Recover) && IsPool(effect.primaryAV);
  if (atOnce && !harmful && &target == &caster &&
      personsGame == PersonsGame::TakesIt) {
    // The caster's own game healed them as it sent the cast, so none of its
    // vitals from before the heal can follow it here, as they can for
    // somebody else's (UpdateNextRestorationTime).
    target.RestoreActorValue(effect.primaryAV, landed.magnitude);
    return;
  }
  const float healed =
    &target == &caster ? 0.f : HealthGiven(target, effect, landed);
  target.ApplyMagicEffect(landed, false, false, caster.GetFormId(), spellId);
  SayHealed(caster, target, spellId, healed);
}

void CastOnSelf(MpActor& caster, const espm::LookupResult& cast,
                float durationMult)
{
  auto& world = *caster.GetParent();
  if (!world.HasEspm()) {
    return;
  }
  const auto read = SpellLanding::ReadHandCast(cast, world.GetEspmCache());
  if (!read || read->castType != espm::SPEL::CastType::FireAndForget ||
      read->delivery != espm::SPEL::Delivery::Self) {
    return;
  }
  LandOnSelfAndAround(caster, cast, read->effects, durationMult,
                      Share::OwnAndOthers, false);
}

void HoldOnSelf(MpActor& caster, const espm::LookupResult& cast)
{
  auto& world = *caster.GetParent();
  const auto read = SpellLanding::ReadHandCast(cast, world.GetEspmCache());
  if (!read || read->castType != espm::SPEL::CastType::Concentration ||
      read->delivery != espm::SPEL::Delivery::Self) {
    return;
  }
  LandOnSelfAndAround(caster, cast, read->effects, 1.f, Share::Own, true);
}

void HoldStream(MpActor& caster, size_t hand, uint64_t streamId,
                const espm::LookupResult& cast)
{
  auto& world = *caster.GetParent();
  const auto read = SpellLanding::ReadHandCast(cast, world.GetEspmCache());
  if (!read || read->castType != espm::SPEL::CastType::Concentration ||
      read->delivery != espm::SPEL::Delivery::Self) {
    return;
  }
  const bool reachesOthers = std::any_of(
    read->effects.begin(), read->effects.end(), [&](const auto& effect) {
      const auto* magic = espm::Convert<espm::MGEF>(
        world.GetEspm()
          .GetBrowser()
          .LookupById(cast.ToGlobalId(effect.effectFormId))
          .rec);
      if (!magic || !effect.effectItem || !effect.effectItem->areaOfEffect) {
        return false;
      }
      const auto data = magic->GetData(world.GetEspmCache()).data;
      return ChangesValue(data) && !data.IsFlagSet(Flags::Hostile);
    });
  if (reachesOthers) {
    QueueStreamSecond(world, caster.GetFormId(), hand, streamId,
                      cast.ToGlobalId(cast.rec->GetId()));
  }
}

}
