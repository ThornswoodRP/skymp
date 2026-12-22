#pragma once

// THORNSWOOD PATCH (Thornswood #9533). A body a script took out of sight, and
// the person's own body flying with collisions off, make no footstep.
// platform_lib/Footfalls.h says why the game played them.
namespace FootfallHook {
void Install();
}
