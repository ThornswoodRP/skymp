#include "ScriptedCast.h"

#include "Explosions.h"
#include "MpActor.h"
#include "PerkEntryPoints.h"
#include "SpellEffects.h"
#include "SpellHolds.h"
#include "SpellLanding.h"
#include "WorldState.h"
#include "formulas/TES5DamageFormula.h"
#include "libespm/espm.h"
#include <map>
#include <spdlog/spdlog.h>

namespace ScriptedCast {
namespace {

// The actors an effect of this area reaches, by form id: from the target, or
// from the caster of a spell cast on oneself, whatever its script names.
std::vector<uint32_t> Reached(MpActor& caster, MpObjectReference& target,
                              uint32_t areaFeet, bool onSelf)
{
  MpObjectReference& from = onSelf ? caster : target;
  if (areaFeet == 0) {
    return from.AsActor() ? std::vector{ from.GetFormId() }
                          : std::vector<uint32_t>{};
  }
  return Explosions::ActorsWithin(from, areaFeet);
}

// What harms is all worked out here, its damage too: no game tells the server
// of a hit by a spell a script cast.
void LandHarm(MpActor& caster, MpActor& target, const SpellEffects::Cast& how,
              uint32_t effectId, const espm::SPEL::EFIT& item)
{
  if (target.IsDead() || !caster.CanHarm(target)) {
    return;
  }
  const auto data =
    espm::GetData<espm::MGEF>(effectId, caster.GetParent()).data;
  espm::Effects::Effect landed{
    effectId,
    PerkEntryPoints::Apply(PerkEntryPoints::EntryPoint::kModSpellMagnitude,
                           caster,
                           { PerkEntryPoints::Subject::Actor(caster),
                             PerkEntryPoints::Subject::Effect(effectId),
                             PerkEntryPoints::Subject::Actor(target) },
                           item.magnitude) *
      TES5DamageFormula::ResistanceMult(target, data.resistValue),
    item.areaOfEffect, item.duration
  };
  target.RecordServerCombatTarget(caster.GetFormId());
  target.ApplyMagicEffect(landed, false, false, caster.GetFormId(),
                          how.spellId);
  if (how.bothStillHere()) {
    static_cast<void>(SpellEffects::RunScripts(caster, target, how, effectId,
                                               item, item.duration));
  }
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

  const auto spellData = spell->GetData(cache);
  const bool onSelf = spellData.spellItem &&
    spellData.spellItem->delivery == espm::SPEL::Delivery::Self;
  std::map<uint32_t, PerkEntryPoints::Landed> landed;

  for (const auto& effect : spellData.effects) {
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
    const auto& data = magicData.data;
    const bool harmful = data.IsFlagSet(espm::MGEF::Flags::Hostile) ||
      data.IsFlagSet(espm::MGEF::Flags::Detrimental);
    const auto kind = SpellHolds::KindOf(data);
    const bool forFoes =
      harmful || (kind && SpellHolds::IsForEnemiesToo(*kind));

    for (const auto reachedId :
         Reached(caster, target, item->areaOfEffect, onSelf)) {
      const auto form = worldState->LookupFormById(reachedId);
      const auto actor = form ? form->AsActor() : nullptr;
      // Nobody harms themselves with what a script casts at somebody, and an
      // area is for those around (SpellValues::CastOnSelf).
      if (!actor ||
          (actor == &caster &&
           ((harmful && !onSelf) || item->areaOfEffect != 0)) ||
          (!forFoes && item->areaOfEffect != 0 &&
           PerkEntryPoints::IsFighting(*actor, caster)) ||
          !SpellLanding::Lands(caster, *actor, lookup, effect,
                               landed[reachedId])) {
        continue;
      }
      SpellLanding::Note(*worldState, effectId, landed[reachedId]);
      SpellEffects::Cast how;
      how.spellId = spellId;
      how.personsGame = SpellValues::PersonsGame::LeavesIt;
      how.bothStillHere = [&] { return here(casterForm) && here(form); };
      if (harmful && !kind) {
        LandHarm(caster, *actor, how, effectId, *item);
      } else {
        static_cast<void>(
          SpellEffects::Land(caster, *actor, how, effectId, *item));
      }
      if (!here(casterForm) || !here(targetForm)) {
        return;
      }
    }
  }
}

}
