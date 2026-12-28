#include "ActiveEffects.h"

#include "MagicEffectScripts.h"
#include "WorldState.h"
#include "libespm/espm.h"

#include <algorithm>

namespace ActiveEffects {
namespace {

// spellId 0: those of every spell.
void End(MpActor& actor, uint32_t spellId)
{
  auto& world = *actor.GetParent();
  const auto formId = actor.GetFormId();
  auto& scripts = world.GetMagicEffectScripts();
  actor.EndEffectsOfSpell(spellId);
  scripts.ForgetForFights(formId, spellId);
  // Last, by the actor's id: a script's end may take it out of the world.
  for (const auto& effect : scripts.EffectsOn(formId)) {
    const auto source = effect->GetSpellId();
    if (source != 0 && (spellId == 0 || source == spellId)) {
      scripts.Finish(effect);
    }
  }
}

}

std::vector<MpActor::ActiveEffect> On(const MpActor& actor)
{
  auto result = actor.GetActiveEffects();
  if (auto* world = actor.GetParent()) {
    for (const auto& effect :
         world->GetMagicEffectScripts().EffectsOn(actor.GetFormId())) {
      if (!effect->IsFinished()) {
        result.push_back({ effect->GetSpellId(), effect->GetBaseEffectId() });
      }
    }
  }
  return result;
}

bool Has(const MpActor& actor, uint32_t effectId)
{
  const auto effects = On(actor);
  return std::any_of(
    effects.begin(), effects.end(),
    [effectId](const auto& effect) { return effect.effectId == effectId; });
}

bool HasKeyword(const MpActor& actor, uint32_t keywordId)
{
  auto* world = actor.GetParent();
  if (!world || !world->HasEspm()) {
    return false;
  }
  const auto effects = On(actor);
  return std::any_of(effects.begin(), effects.end(), [&](const auto& effect) {
    const auto keywords = world->GetEspm()
                            .GetBrowser()
                            .LookupById(effect.effectId)
                            .GetGlobalKeywordIds(world->GetEspmCache());
    return std::find(keywords.begin(), keywords.end(), keywordId) !=
      keywords.end();
  });
}

bool EndSpell(MpActor& actor, uint32_t spellId)
{
  const auto effects = On(actor);
  if (spellId == 0 ||
      std::none_of(
        effects.begin(), effects.end(),
        [spellId](const auto& effect) { return effect.spellId == spellId; })) {
    return false;
  }
  End(actor, spellId);
  return true;
}

void EndEverySpell(MpActor& actor)
{
  actor.EditSpellWards() = {};
  End(actor, 0);
}

}
