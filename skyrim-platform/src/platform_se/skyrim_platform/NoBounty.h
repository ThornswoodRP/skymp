#pragma once

// THORNSWOOD (Thornswood #10415). Skyrim gives nobody a bounty: no crime
// charges one, and no script or console command can store one.
// platform_lib/NoBountyPatch.h says why and what the bytes are.
namespace NoBounty {
// Called synchronously in SKSEPlugin_Load, before any crime can happen.
bool Install();
}
