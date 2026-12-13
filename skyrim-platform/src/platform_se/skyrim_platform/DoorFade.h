#pragma once

namespace DoorFade {
// Called synchronously in SKSEPlugin_Load, before any door is pressed.
// Thornswood #8996: see platform_lib/DoorFadePatch.h.
bool Install();
}
