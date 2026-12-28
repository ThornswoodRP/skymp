#pragma once
#include <cstddef>
#include <cstdint>
#include <vector>

class MpObjectReference;
class WorldState;
class NiPoint3;

// THORNSWOOD (Thornswood #8582). An explosion set off by the server: a
// destruction stage's own (a hanging oil lamp breaking) or one a script
// places with PlaceAtMe (TrapOilPool's burning oil). Before this the server
// set off none: PlaceAtMe refused every explosion, and no stage existed to
// set one off, so nothing an explosion reaches (an oil pool under a lamp, an
// NPC beside it) ever learned of it.
//
// Everything whose model the explosion's sphere touches (DistanceToModel),
// the reference it goes off at left out, gets the game's OnHit with the
// explosion as its source, and OnMagicEffectApply for each effect of its
// enchantment, as the game's own explosions give them; that is what sets
// off an oil pool (TrapExplosiveGas). A destructible object takes the
// explosion's damage as damage from outside (MpObjectReference::DamageObject),
// and an NPC takes it to its health, with the health damage of the
// explosion's enchantment. People's characters are left alone: each client
// sets the explosion off in its own game, which hurts its own character the
// way it hurts it anywhere else.
namespace Explosions {

// tellClients: whether every client near the reference is asked to set the
// explosion off there (its sight, sound and its harm to their own
// character). Left false for a destruction stage's explosion, which each
// client's game sets off itself when it shows the stage.
//
// Returns how many references the explosion reached.
size_t Detonate(MpObjectReference& at, uint32_t explosionId,
                uint32_t causeActorId, bool tellClients);

// Its sight and sound alone, in every game near the reference: the explosion
// a spell's effect names, whose harm is the effect's (ScriptedCast).
void Show(MpObjectReference& at, uint32_t explosionId);

// How far the point is from what the reference's model fills: its base's
// object bounds, turned by its heading and sized by its record's scale. The
// game finds what an explosion reaches by the shapes its sphere touches, so
// a wide oil pool is reached at its edge. A reference whose base has no
// bounds counts as its position. Turns about the other two axes are not
// counted (oil pools and lamps stand level).
float DistanceToModel(WorldState& worldState, MpObjectReference& target,
                      const NiPoint3& point);

// The actors a magic effect's area reaches from where the reference stands,
// itself among them when it is one, by form id: a spell's area is a sphere
// too, given in feet.
std::vector<uint32_t> ActorsWithin(MpObjectReference& from, uint32_t areaFeet);

}
