#pragma once

#include "NapiHelper.h"

namespace CameraApi {
Napi::Value WorldPointToScreenPoint(const Napi::CallbackInfo& info);
Napi::Value SetCameraFov(const Napi::CallbackInfo& info);
Napi::Value SetCharacterPortraitCamera(const Napi::CallbackInfo& info);
void ClearCharacterPortrait(bool restoreMode = true);
void CheckCharacterPortrait();
Napi::Value SetObservationStageControls(const Napi::CallbackInfo& info);
Napi::Value ObserveLoadedActor(const Napi::CallbackInfo& info);
void ClearLoadedObservation(bool restoreMode = true);
void CheckLoadedObservation();

inline void Register(Napi::Env env, Napi::Object& exports)
{
  exports.Set("worldPointToScreenPoint",
              Napi::Function::New(
                env, NapiHelper::WrapCppExceptions(WorldPointToScreenPoint)));
  exports.Set("setObservationStageControls",
              Napi::Function::New(env, NapiHelper::WrapCppExceptions(SetObservationStageControls)));
  exports.Set("observeLoadedActor",
              Napi::Function::New(env, NapiHelper::WrapCppExceptions(ObserveLoadedActor)));
  exports.Set("setCharacterPortraitCamera",
              Napi::Function::New(env, NapiHelper::WrapCppExceptions(SetCharacterPortraitCamera)));
  exports.Set(
    "setCameraFOV",
    Napi::Function::New(env, NapiHelper::WrapCppExceptions(SetCameraFov)));
}
}
