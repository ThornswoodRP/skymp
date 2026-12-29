#pragma once
#include <cstdint>

class MpActor;
class MpObjectReference;

// THORNSWOOD (Thornswood #9919). Spell.Cast in a script: what the spell does
// to those it lands on, on the server. Odin's Accelerated Decay poisons
// whoever stands near the body this way.
//
// Each effect lands on the target, or with an area on every actor inside it,
// where the spell's and the effect's own conditions and level allow, for its
// magnitude after the caster's perks and, for one that hurts (Hostile or
// Detrimental), the target's resistance. The explosion of an effect is shown
// by every game near. Until Thornswood #10588 one that hurts nobody did
// nothing, so Shadow Weave never hid its caster again.
namespace ScriptedCast {

void Cast(MpActor& caster, MpObjectReference& target, uint32_t spellId);

}
