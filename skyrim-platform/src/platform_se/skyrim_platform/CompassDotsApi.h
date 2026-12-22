#pragma once
#include "NapiHelper.h"

// THORNSWOOD PATCH (Thornswood #9816). setCompassDots, see CompassDots.h in
// platform_lib.
namespace CompassDotsApi {
Napi::Value SetCompassDots(const Napi::CallbackInfo& info);

inline void Register(Napi::Env env, Napi::Object& exports)
{
  exports.Set("setCompassDots",
              Napi::Function::New(
                env, NapiHelper::WrapCppExceptions(SetCompassDots)));
}
}
