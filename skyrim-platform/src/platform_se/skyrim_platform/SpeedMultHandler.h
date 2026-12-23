#pragma once

// THORNSWOOD (Thornswood #4663). A SpeedMult change moves the actor at once:
// platform_lib/SpeedMultHandlerPatch.h says why and what is written.
namespace SpeedMultHandler {
// Called synchronously in SKSEPlugin_Load, after the game's C++ start-up
// list filled the actor value handler table and before any actor exists.
bool Install();
}
