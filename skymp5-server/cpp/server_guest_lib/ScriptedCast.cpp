#include "ScriptedCast.h"

#include "Explosions.h"
#include "MagicEffectScripts.h"
#include "MpActor.h"
#include "PerkEntryPoints.h"
#include "SpellLanding.h"
#include "WorldState.h"
#include "formulas/TES5DamageFormula.h"
#include "libespm/espm.h"
#include <set>
#include <spdlog/spdlog.h>

namespace ScriptedCast {
namespace {

// The actors an effect of this area reaches from the target, by form id.
std::vector<uint32_t> Reached(MpObjectReference& target, uint32_t areaFeet)
{
  if (areaFeet == 0) {
    return target.AsActor() ? std::vector{ target.GetFormId() }
                            : std::vector<uint32_t>{};
  }
  constexpr float kUnitsPerFoot = 21.3333f;
  const float radius = static_cast<float>(areaFeet) * kUnitsPerFoot;
  auto worldState = target.GetParent();
  const auto pos = target.GetPos();
  std::vector<uint32_t> reached;
  for (const auto neighbour : worldState->GetNeighborsByPosition(
         target.GetCellOrWorld().ToFormId(worldState->espmFiles),
         static_cast<int16_t>(pos.x / 4096),
         static_cast<int16_t>(pos.y / 4096))) {
    const auto actor = neighbour ? neighbour->AsActor() : nullptr;
    if (actor && !actor->IsDisabled() &&
        actor->GetCellOrWorld() == target.GetCellOrWorld() &&
        Explosions::DistanceToModel(*worldState, *actor, pos) <= radius) {
      reached.push_back(actor->GetFormId());
    }
  }
  return reached;
}

}

void Cast(MpActor& caster, MpObjectReference& target, uint32_t spellId)
{
  auto worldState = caster.GetParent();
  if (!worldState || !worldState->HasEspm()) {
    return;
  }
  const auto& browser = worldState->GetEspm().GetBrowser();
  auto& cache = worldState->GetEspmCache();
  const auto lookup = browser.LookupById(spellId);
  const auto spell = espm::Convert<espm::SPEL>(lookup.rec);
  if (!spell) {
    spdlog::error("ScriptedCast - {:x} is not a spell", spellId);
    return;
  }
  // Held: what lands may take either out of the world.
  const auto casterForm = worldState->LookupFormById(caster.GetFormId());
  const auto targetForm = worldState->LookupFormById(target.GetFormId());
  auto here = [&](const std::shared_ptr<MpForm>& form) {
    return form && worldState->LookupFormById(form->GetFormId()) == form;
  };

  for (const auto& effect : spell->GetData(cache).effects) {
    const auto item = effect.effectItem;
    const auto effectId = lookup.ToGlobalId(effect.effectFormId);
    const auto magicLookup = browser.LookupById(effectId);
    const auto magic = espm::Convert<espm::MGEF>(magicLookup.rec);
    if (!item || !magic) {
      continue;
    }
    const auto magicData = magic->GetData(cache);
    if (magicData.explosion) {
      Explosions::Show(target, magicLookup.ToGlobalId(magicData.explosion));
    }
    if (!magicData.data.IsFlagSet(espm::MGEF::Flags::Hostile) &&
        !magicData.data.IsFlagSet(espm::MGEF::Flags::Detrimental)) {
      static std::set<uint32_t> said;
      if (said.insert(effectId).second) {
        spdlog::warn("ScriptedCast - effect {:x} of spell {:x} hurts nobody, "
                     "and the server does nothing for it (said once per "
                     "effect)",
                     effectId, spellId);
      }
      continue;
    }

    for (const auto reachedId : Reached(target, item->areaOfEffect)) {
      const auto form = worldState->LookupFormById(reachedId);
      const auto actor = form ? form->AsActor() : nullptr;
      if (!actor || actor == &caster || actor->IsDead() ||
          !SpellLanding::Lands(caster, *actor, lookup, effect, {})) {
        continue;
      }
      espm::Effects::Effect landed{
        effectId,
        PerkEntryPoints::Apply(
          PerkEntryPoints::EntryPoint::kModSpellMagnitude, caster,
          { PerkEntryPoints::Subject::Actor(caster),
            PerkEntryPoints::Subject::Effect(effectId),
            PerkEntryPoints::Subject::Actor(*actor) },
          item->magnitude) *
          TES5DamageFormula::ResistanceMult(*actor, magicData.data.resistValue),
        item->areaOfEffect, item->duration
      };
      actor->RecordServerCombatTarget(caster.GetFormId());
      actor->ApplyMagicEffect(landed, false, false, caster.GetFormId());
      if (here(form) && here(casterForm) &&
          magicData.data.effectType == espm::MGEF::EffectType::Script &&
          worldState->GetMagicEffectScripts().CanRunWhole(effectId)) {
        worldState->GetMagicEffectScripts().OnEffectApplied(*actor, &caster,
                                                            landed);
      }
      if (!here(casterForm) || !here(targetForm)) {
        return;
      }
    }
  }
}

}
