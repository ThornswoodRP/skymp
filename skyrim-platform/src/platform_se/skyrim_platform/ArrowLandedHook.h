#pragma once
#include "NapiHelper.h"

// THORNSWOOD PATCH (Thornswood #8993). Every game drew its own arrows and
// each landed where that game's own physics put it, so no two screens had the
// same arrows lying around. This tells the game's scripts when an arrow comes
// to rest in the world ("arrowLanded"), so the shooter's game can tell the
// server where it lies and every game can take its own drawn copy away.
namespace ArrowLandedHook {
void Install();

// Sends "arrowLanded" for each arrow that came to rest since the last call.
// Called on the game's update, where scripts may run.
void SendLandings(Napi::Env env);
}
