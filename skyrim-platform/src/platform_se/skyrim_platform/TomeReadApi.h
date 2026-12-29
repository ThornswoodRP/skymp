#pragma once

#include "NapiHelper.h"

// THORNSWOOD PATCH (Thornswood #4618). A spell tome teaches nothing and stays
// in the pack when it is read, and the scripts are told, so the server rules
// on it first. platform_lib/TomeRead.h says why and where the game reads one.
namespace TomeReadApi {
bool Install();

// The game reads every tome itself again.
void Clear();

// setTomeReadsAsked(asked): while asked, the game does nothing for a spell
// tome this character reads, and "tomeRead" is sent instead. False, changing
// nothing, when the game's reads could not be hooked.
Napi::Value SetTomeReadsAsked(const Napi::CallbackInfo& info);

void Register(Napi::Env env, Napi::Object& exports);
}
