#pragma once

namespace PrecipitationOcclusion {
// Called synchronously in SKSEPlugin_Load, before anything is drawn.
// Thornswood #8967: see platform_lib/PrecipitationOcclusionPatch.h.
bool Install();
}
