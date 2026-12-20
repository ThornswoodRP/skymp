#pragma once
#include "NapiHelper.h"
namespace DungeonGeometryApi {
Napi::Value Check(const Napi::CallbackInfo& info);
inline void Register(Napi::Env env, Napi::Object& exports) {
  exports.Set("dungeonGeometryVersion", Napi::Number::New(env, 4));
  exports.Set("checkDungeonGeometry", Napi::Function::New(env, NapiHelper::WrapCppExceptions(Check)));
}
}
