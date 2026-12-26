#pragma once

#include "NapiHelper.h"

// THORNSWOOD (Thornswood #10192). A server NPC's arrow flies at whoever the
// server says it is shot at. platform_lib/ShotAim.h says why and what the
// bytes are.
namespace ShotAimApi {
// Called synchronously in SKSEPlugin_Load, before any weapon is fired.
bool Install();

// setShotTarget(shooterFormId, targetFormId): the next shot of the bow or
// crossbow in the shooter's hands is aimed at the target. 0 takes it away.
Napi::Value SetShotTarget(const Napi::CallbackInfo& info);

void Register(Napi::Env env, Napi::Object& exports);
}
