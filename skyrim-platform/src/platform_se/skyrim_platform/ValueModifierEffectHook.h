#pragma once

// THORNSWOOD PATCH (Thornswood #8410). The person's own game leaves the
// change of health, stamina or magicka of what they drink or eat to the
// server. See ConsumedValueEffects.h in platform_lib.
namespace ValueModifierEffectHook {
void Install();
}
