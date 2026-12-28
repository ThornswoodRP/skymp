#pragma once
#include <cstdint>
#include <vector>

#include "MpActor.h"

// THORNSWOOD (Thornswood #10588). The magic effects on an actor now, wherever
// the server keeps each: those it holds on a value, those it holds the actor
// by (SpellHolds) and those whose scripts run (MagicEffectScripts). Until this
// nothing knew them together or whose spell put them there, so a script could
// neither ask for one nor take a spell off again.
namespace ActiveEffects {

std::vector<MpActor::ActiveEffect> On(const MpActor& actor);

// HasMagicEffect and HasMagicEffectKeyword (ObjectReference.HasEffectKeyword).
bool Has(const MpActor& actor, uint32_t effectId);
bool HasKeyword(const MpActor& actor, uint32_t keywordId);

// Actor.DispelSpell: whether the spell had anything on the actor.
bool EndSpell(MpActor& actor, uint32_t spellId);

// Actor.DispelAllSpells: every spell, scroll and enchantment's, and the wards
// it holds. What was eaten or drunk stays.
void EndEverySpell(MpActor& actor);

}
