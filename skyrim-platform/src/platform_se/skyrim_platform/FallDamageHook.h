#pragma once
#include "NapiHelper.h"

// Thornswood #8899. Only the game's two applications of falling damage.
namespace FallDamageHook {
void Install();
void Clear();
void Send(Napi::Env env);
}
