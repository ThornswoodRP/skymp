#pragma once

// THORNSWOOD PATCH (Thornswood #9823). The spells of a character on the list
// make no sound. platform_lib/QuietCasters.h says how the game makes them.
namespace QuietCastingHook {
void Install();
}
