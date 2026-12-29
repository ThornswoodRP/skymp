#pragma once
#include <cstdint>
#include <optional>
#include <vector>

#include "PerkEntryPoints.h"
#include "libespm/SPEL.h"

class MpActor;
class WorldState;
namespace espm {
class CompressedFieldsCache;
struct LookupResult;
}

// THORNSWOOD (Thornswood #9889, #9919). Whether one effect of a spell lands
// on an actor: the server's answer, from the spell's conditions beside the
// effect, the magic effect's own, and the target's level for the effects the
// game holds to it.
namespace SpellLanding {

// What a hand casts: a spell, or the enchantment of the staff it holds, or a
// scroll, which both list their effects as a spell does. A scroll is cast
// once, so it reads as FireAndForget.
struct HandCast
{
  espm::SPEL::CastType castType = espm::SPEL::CastType::ConstantEffect;
  espm::SPEL::Delivery delivery = espm::SPEL::Delivery::Self;
  std::vector<espm::SPEL::Effect> effects;
};

// None for anything else (a power, a shout, a potion).
std::optional<HandCast> ReadHandCast(const espm::LookupResult& cast,
                                     espm::CompressedFieldsCache& cache);

// landed: those of the spell's effects that landed before this one.
bool Lands(const MpActor& caster, const MpActor& target,
           const espm::LookupResult& spell, const espm::SPEL::Effect& effect,
           const PerkEntryPoints::Landed& landed);

// The same for an effect no record holds: one somebody brewed or put on a
// weapon. It has the magic effect's own conditions and no others.
bool EffectLands(const MpActor& caster, const MpActor& target,
                 uint32_t effectId, float magnitude,
                 const PerkEntryPoints::Landed& landed);

// One more effect of this cast has landed.
void Note(WorldState& world, uint32_t effectId,
          PerkEntryPoints::Landed& landed);

// Thornswood #10588. An effect that holds for a time and lands only on
// somebody in a fight, as it is without asking for the fight: the game goes on
// asking while its spell lasts (Ocato's Spell Trigger, half an hour), and the
// server's scripts are told when a fight begins
// (MagicEffectScripts::KeepForFights). std::nullopt for any other effect.
std::optional<espm::SPEL::Effect> WithoutFight(
  const espm::SPEL::Effect& effect);
}
