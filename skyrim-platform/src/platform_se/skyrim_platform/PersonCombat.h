#pragma once

// THORNSWOOD (Thornswood #8574). A person's character (this game's copy of
// another person) never starts Skyrim's own combat, so the local character
// is not held in combat by it: no red marker and no fight music left on
// after a fight between people. platform_lib/PersonCombatPatch.h says why
// and what the bytes are.
namespace PersonCombat {
// Called synchronously in SKSEPlugin_Load, after PersonBases::Install and
// before any actor's AI runs.
bool Install();
}
