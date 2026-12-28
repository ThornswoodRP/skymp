#pragma once
#include <napi.h>

namespace MountApi {
void ClientClosed();
void BeforeLoad();
void ForgetStorm();
void Register(Napi::Env env, Napi::Object& exports);
}
