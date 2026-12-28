#include "SpellEffects.h"

#include "MagicEffectScripts.h"
#include "MpActor.h"
#include "PerkEntryPoints.h"
#include "SpellHolds.h"
#include "SpellValues.h"
#include "WorldState.h"
#include "gamemode_events/EffectBanishEvent.h"
#include "libespm/espm.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace SpellEffects {
namespace {
using EffectType = espm::MGEF::EffectType;
using Flags = espm::MGEF::Flags;

// The kinds whose conditions say themselves what they do to the dead: Odin's
// Accelerated Decay asks for a body. Any other does nothing to one.
bool MayLandOnTheDead(EffectType effectType)
{
  return effectType == EffectType::Script ||
    effectType == EffectType::SoulTrap || effectType == EffectType::Banish;
}
}

uint32_t SecondsOf(const espm::SPEL::EFIT& item, float durationMult)
{
  return static_cast<uint32_t>(std::clamp(
    std::round(static_cast<double>(item.duration) * durationMult), 0.0,
    static_cast<double>(std::numeric_limits<uint32_t>::max())));
}

bool RunScripts(MpActor& caster, MpActor& target, const Cast& cast,
                uint32_t effectId, const espm::SPEL::EFIT& item,
                uint32_t seconds)
{
  auto& world = *caster.GetParent();
  const auto effect = espm::GetData<espm::MGEF>(effectId, &world).data;
  if (target.IsDead() && !MayLandOnTheDead(effect.effectType)) {
    return true;
  }
  auto& scripts = world.GetMagicEffectScripts();
  // One whose scripts call something the server lacks could do half of its
  // work to somebody else (MagicEffectScripts::CanRunWhole).
  if (&caster != &target && !scripts.CanRunWhole(effectId)) {
    return true;
  }
  scripts.OnEffectApplied(
    target, &caster, { effectId, item.magnitude, item.areaOfEffect, seconds },
    cast.streamed, cast.spellId);
  return cast.bothStillHere();
}

bool Land(MpActor& caster, MpActor& target, const Cast& cast,
          uint32_t effectId, const espm::SPEL::EFIT& item)
{
  auto& world = *caster.GetParent();
  const auto effect = espm::GetData<espm::MGEF>(effectId, &world).data;
  const bool banishes = effect.effectType == EffectType::Banish;
  if (banishes && !PerkEntryPoints::IsCommanded(target)) {
    return true; // Only what somebody summoned goes home.
  }
  if (effect.IsFlagSet(Flags::Hostile) && &target != &caster) {
    if (!caster.CanHarm(target)) {
      return true;
    }
    if (!target.IsDead()) {
      target.RecordServerCombatTarget(caster.GetFormId());
    }
  }

  auto seconds = SecondsOf(item, cast.durationMult);
  if (SpellValues::ChangesValue(effect)) {
    SpellValues::Land(caster, target, cast.spellId, effectId, item,
                      cast.durationMult, cast.personsGame);
    if (!cast.bothStillHere()) {
      return false;
    }
  } else if (const auto kind = SpellHolds::KindOf(effect)) {
    const float held =
      SpellHolds::Land(caster, target, *kind,
                       static_cast<float>(item.duration) * cast.durationMult,
                       cast.spellId, effectId);
    if (!cast.bothStillHere()) {
      return false;
    }
    if (held <= 0.f) {
      return true;
    }
    // The gamemode may have made it shorter.
    seconds = static_cast<uint32_t>(std::max(1.f, std::round(held)));
  }

  if (!RunScripts(caster, target, cast, effectId, item, seconds)) {
    return false;
  }
  if (banishes) {
    EffectBanishEvent(target.GetFormId(), caster.GetFormId(), effectId)
      .Fire(&world);
    return false; // Whoever listens sends it back.
  }
  return true;
}

}
