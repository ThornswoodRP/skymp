#pragma once
#include <cstddef>
#include <cstdint>

class MpObjectReference;

// THORNSWOOD (Thornswood #8582). An explosion set off by the server: a
// destruction stage's own (a hanging oil lamp breaking) or one a script
// places with PlaceAtMe (TrapOilPool's burning oil). Before this the server
// set off none: PlaceAtMe refused every explosion, and no stage existed to
// set one off, so nothing an explosion reaches (an oil pool under a lamp, an
// NPC beside it) ever learned of it.
//
// Everything within the explosion's radius of the reference it goes off at,
// the reference itself left out, gets the game's OnHit with the explosion as
// its source, as the game's own explosions give it; that is what sets off an
// oil pool (TrapExplosiveGas.onHit). A destructible object takes the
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

}
