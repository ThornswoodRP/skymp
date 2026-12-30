#pragma once

#include "NapiHelper.h"

namespace CameraApi {
Napi::Value WorldPointToScreenPoint(const Napi::CallbackInfo& info);
Napi::Value SetCameraFov(const Napi::CallbackInfo& info);
Napi::Value SetCameraFovPreference(const Napi::CallbackInfo& info);
Napi::Value GetCameraFov(const Napi::CallbackInfo& info);
void ClearCameraFovPreference();
Napi::Value SetCharacterPortraitCamera(const Napi::CallbackInfo& info);
Napi::Value SaveCharacterPortrait(const Napi::CallbackInfo& info);
void ClearCharacterPortrait(bool restoreMode = true);
void CheckCharacterPortrait();
Napi::Value SetObservationStageControls(const Napi::CallbackInfo& info);
Napi::Value ObserveLoadedActor(const Napi::CallbackInfo& info);
void ClearLoadedObservation(bool restoreMode = true);
void CheckLoadedObservation();
Napi::Value SetExperimentalRoomCamera(const Napi::CallbackInfo& info);
Napi::Value UpdateRoomPreview(const Napi::CallbackInfo& info);
void ClearRoomCamera(bool restoreMode = true);
void CheckRoomCamera();
Napi::Value UpdatePlacement(const Napi::CallbackInfo& info);
Napi::Value EndPlacement(const Napi::CallbackInfo& info);
void ClearPlacement();
void CheckPlacement();

inline void Register(Napi::Env env, Napi::Object& exports)
{
  exports.Set("worldPointToScreenPoint",
              Napi::Function::New(
                env, NapiHelper::WrapCppExceptions(WorldPointToScreenPoint)));
  exports.Set("setObservationStageControls",
              Napi::Function::New(env, NapiHelper::WrapCppExceptions(SetObservationStageControls)));
  exports.Set("observeLoadedActor",
              Napi::Function::New(env, NapiHelper::WrapCppExceptions(ObserveLoadedActor)));
  exports.Set("setExperimentalRoomCamera",
              Napi::Function::New(env, NapiHelper::WrapCppExceptions(SetExperimentalRoomCamera)));
  exports.Set("updateRoomPreview",
              Napi::Function::New(env, NapiHelper::WrapCppExceptions(UpdateRoomPreview)));
  exports.Set("updatePlacement",
              Napi::Function::New(env, NapiHelper::WrapCppExceptions(UpdatePlacement)));
  exports.Set("endPlacement",
              Napi::Function::New(env, NapiHelper::WrapCppExceptions(EndPlacement)));
  exports.Set("setCharacterPortraitCamera",
              Napi::Function::New(env, NapiHelper::WrapCppExceptions(SetCharacterPortraitCamera)));
  exports.Set("saveCharacterPortrait",
              Napi::Function::New(env, NapiHelper::WrapCppExceptions(SaveCharacterPortrait)));
  exports.Set(
    "setCameraFOV",
    Napi::Function::New(env, NapiHelper::WrapCppExceptions(SetCameraFov)));
  exports.Set("setCameraFOVPreference",
              Napi::Function::New(
                env, NapiHelper::WrapCppExceptions(SetCameraFovPreference)));
  exports.Set(
    "getCameraFOV",
    Napi::Function::New(env, NapiHelper::WrapCppExceptions(GetCameraFov)));
}
}
