#pragma once
#include "NapiHelper.h"

namespace MapCenterApi {
Napi::Value Center(const Napi::CallbackInfo& info);
inline void Register(Napi::Env env, Napi::Object& exports)
{
  exports.Set("centerWorldMap", Napi::Function::New(env, NapiHelper::WrapCppExceptions(Center)));
}
}
