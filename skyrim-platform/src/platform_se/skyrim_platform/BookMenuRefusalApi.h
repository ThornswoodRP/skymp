#pragma once

#include "NapiHelper.h"

// THORNSWOOD PATCH (Thornswood #8872). The game leaves a book record the
// scripts took over closed, and tells them which copy was read.
// platform_lib/BookMenuRefusal.h says why and where the game opens a book.
namespace BookMenuRefusalApi {
bool Install();

// Every book opens as the game has it again.
void Clear();

// setBookMenuRefused(bookFormId, refused): while refused, the game's own open
// of that book record opens nothing and "bookMenuRefused" is sent instead.
// False, refusing nothing, when it is not a book or the game's opens could
// not be hooked.
Napi::Value SetBookMenuRefused(const Napi::CallbackInfo& info);

void Register(Napi::Env env, Napi::Object& exports);
}
