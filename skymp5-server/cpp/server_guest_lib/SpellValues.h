#pragma once
#include <chrono>
#include <cstddef>
#include <cstdint>

#include "libespm/MGEF.h"
#include "libespm/SPEL.h"

class MpActor;
namespace espm {
struct LookupResult;
}

// THORNSWOOD (Thornswood #10532, #10533). What a spell does to an actor's
// values: a heal, an armour spell, a resistance, a curse. The server works
// out every hit and holds everybody's health, so a value a spell changes only
// in the caster's own game counts for nobody. Until this the server knew two
// such spells by their form ids, Healing and Oakflesh.
//
// What a spell takes from its target's health is not here: that is its
// damage (TES5DamageFormula), dealt at the hit.
namespace SpellValues {

// Whether an effect is one that lands here.
bool ChangesValue(const espm::MGEF::DATA& effect);

// Whether a person's own game does its part of the effect, as it does for a
// spell that lands on them there: it takes the stamina and magicka the effect
// costs them, and gives a caster what they cast on themselves. It leaves what
// a weapon's enchantment does to them to the server (ValueModifierEffectHook),
// and what a script cast (ScriptedCast) never reached it.
enum class PersonsGame
{
  TakesIt,
  LeavesIt,
};

// One effect of a spell lands on target. Its conditions have been asked
// (SpellLanding::Lands). durationMult is how many times its usual time it
// holds. Health it gives to somebody else is said to the gamemode
// (onSpellHealed), which may take either out of the world.
void Land(MpActor& caster, MpActor& target, uint32_t spellId,
          uint32_t effectId, const espm::SPEL::EFIT& item, float durationMult,
          PersonsGame personsGame = PersonsGame::TakesIt);

// A spell cast once on oneself: what it gives its caster, and what its
// friendly effects with an area give the others there, except whoever the
// caster is fighting. One that calms or rallies (SpellHolds) is for whoever
// is there, fighting or not. A harmful effect with an area lands with its hit.
void CastOnSelf(MpActor& caster, const espm::LookupResult& cast,
                float durationMult);

// A stream cast on oneself (Grand Healing) gives the others there one
// second's worth each second the hand holds it. streamId is
// MpActor::BeginSpellStream's. What it heals its caster is
// MpActor::BeginSelfHealing's.
void HoldStream(MpActor& caster, size_t hand, uint64_t streamId,
                const espm::LookupResult& cast);

// Thornswood #10536. One second of a spell held on oneself (Healing), for a
// server NPC: nobody's game tells the server what it healed.
void HoldOnSelf(MpActor& caster, const espm::LookupResult& cast);

// The College's strain has shut the caster's Restoration off.
bool IsRestorationRefused(const MpActor& caster);

}
