#pragma once

namespace FurnitureLoadClear {
// Called synchronously in SKSEPlugin_Load, before the game runs any AI.
// Thornswood #8722: see platform_lib/FurnitureLoadClearPatch.h.
bool Install();
}
