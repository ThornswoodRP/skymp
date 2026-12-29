#pragma once
#include <cstdint>
#include <functional>

#include "SpellValues.h"
#include "libespm/SPEL.h"

class MpActor;

// THORNSWOOD (Thornswood #10588). One effect of a spell lands on an actor:
// everything the server does for it, in one place. What it does to a value
// (SpellValues), what it holds the actor by (SpellHolds), and then the
// effect's own scripts, whatever kind of effect it is. Nobody's own game runs
// them, since every client blocks script events. Until this only an effect
// that was nothing but a script ran its scripts when a spell hit somebody, so
// Damage Equipment, Dirge, Dazzling Flash and more did part of what they say,
// or nothing.
namespace SpellEffects {

struct Cast
{
  // The spell, scroll or staff's enchantment.
  uint32_t spellId = 0;
  // How many times its usual time each effect holds.
  float durationMult = 1.f;
  // One more moment of a stream.
  bool streamed = false;
  // Whether the person's own game does its part of it too. It has no part in
  // what a script cast (ScriptedCast) or a weapon's enchantment.
  SpellValues::PersonsGame personsGame = SpellValues::PersonsGame::TakesIt;
  // Whether caster and target are both still who they were. Asked after each
  // thing that may take one out of the world.
  std::function<bool()> bothStillHere;
};

// Its conditions have been asked (SpellLanding::Lands). False when caster or
// target is no longer here, or on its way out: a summoned creature an effect
// banishes is the gamemode's to send back.
bool Land(MpActor& caster, MpActor& target, const Cast& cast,
          uint32_t effectId, const espm::SPEL::EFIT& item);

// The last step alone, for an effect whose doing was done already.
bool RunScripts(MpActor& caster, MpActor& target, const Cast& cast,
                uint32_t effectId, const espm::SPEL::EFIT& item,
                uint32_t seconds);

// How long an effect holds in seconds.
uint32_t SecondsOf(const espm::SPEL::EFIT& item, float durationMult);

}
