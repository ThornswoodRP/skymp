#pragma once

// THORNSWOOD PATCH (Thornswood #10534). How long a spell, a blow or a poison
// freezes anybody is the server's answer: three seconds for a person, then
// none for a while, one for a boss. The game's own Paralysis effect starts in
// each game as the projectile lands there, for the spell's whole time, and
// throws the actor to the ground. So in this game such an effect keeps its
// name, its look and its place in the list and does nothing, and who is
// frozen comes from the server (isFrozen, frozen.ts in skymp5-client).
namespace ParalysisLeftToServer {
// Once the plugins are loaded and before anything is cast.
void Install();
}
