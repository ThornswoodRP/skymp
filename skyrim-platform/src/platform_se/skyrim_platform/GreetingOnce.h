#pragma once

// THORNSWOOD (Thornswood #9537). An NPC says each of their hellos once while
// somebody stands near them, and may say them again when that person has
// walked off and come back. platform_lib/GreetingLines.h says why and what
// the bytes are.
namespace GreetingOnce {
// Called synchronously in SKSEPlugin_Load, before any actor's AI runs.
bool Install();

// Called on the game's thread, every update: ends the approaches the local
// character has walked away from.
void Update();
}
