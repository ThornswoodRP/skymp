#include "CameraApi.h"
#include "CameraFov.h"
#include "BrowserApi.h"
#include "CallNativeApi.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <optional>
#include "InvalidArgumentException.h"
#include "NullPointerException.h"

Napi::Value CameraApi::WorldPointToScreenPoint(const Napi::CallbackInfo& info)
{
  auto camera = RE::PlayerCamera::GetSingleton();
  if (!camera)
    throw NullPointerException("camera");
  auto camRoot = camera->cameraRoot;
  if (!camRoot)
    throw NullPointerException("camNode");
  auto n = camRoot->children.size();

  RE::NiCamera* niCamera = nullptr;
  for (uint16_t i = 0; i < n; ++i) {
    auto niAvObject = camRoot->children[i];
    if (!niAvObject)
      continue;
    niCamera = netimmerse_cast<RE::NiCamera*>(niAvObject.get());
    if (niCamera)
      break;
  }
  if (!niCamera)
    throw NullPointerException("matrix");

  auto length = info.Length();

  auto res = Napi::Array::New(info.Env(), length);

  char argNameForExtract[5] = "argX";

  for (size_t i = 0; i < length; ++i) {

    size_t charSizeT = static_cast<size_t>('0') + i;
    if (charSizeT <= 255 && i <= 9) {
      argNameForExtract[3] = static_cast<char>(charSizeT);
    }

    auto posExtracted =
      NapiHelper::ExtractNiPoint3(info[i], argNameForExtract);
    RE::NiPoint3 pos = { posExtracted[0], posExtracted[1], posExtracted[2] };
    float outX, outY, outZ;
    RE::NiCamera::WorldPtToScreenPt3(niCamera->worldToCam, niCamera->port, pos,
                                     outX, outY, outZ, 1.f);

    auto jsPos = Napi::Array::New(info.Env(), 3);
    jsPos.Set(static_cast<uint32_t>(0), Napi::Number::New(info.Env(), outX));
    jsPos.Set(static_cast<uint32_t>(1), Napi::Number::New(info.Env(), outY));
    jsPos.Set(static_cast<uint32_t>(2), Napi::Number::New(info.Env(), outZ));
    res.Set(static_cast<uint32_t>(i), jsPos);
  }

  return res;
}

// Thornswood #7200. Skyrim Platform had no call that sets the camera's field
// of view (SetCameraFOV is only a console command, and a plugin cannot run
// one), so the Settings page's field of view never reached the camera. The
// player camera keeps the angle it draws the world with in worldFOV, and the
// one it draws the first person arms with in firstPersonFOV: the same two
// angles the console's fov command takes.
Napi::Value CameraApi::SetCameraFov(const Napi::CallbackInfo& info)
{
  auto worldFov = NapiHelper::ExtractDouble(info[0], "worldFov");
  auto firstPersonFov = NapiHelper::ExtractDouble(info[1], "firstPersonFov");
  if (!CameraFov::IsValid(worldFov))
    throw InvalidArgumentException("worldFov", worldFov);
  if (!CameraFov::IsValid(firstPersonFov))
    throw InvalidArgumentException("firstPersonFov", firstPersonFov);

  auto camera = RE::PlayerCamera::GetSingleton();
  if (!camera)
    throw NullPointerException("camera");
  camera->worldFOV = static_cast<float>(worldFov);
  camera->firstPersonFOV = static_cast<float>(firstPersonFov);
  return info.Env().Undefined();
}

extern CallNativeApi::NativeCallRequirements g_nativeCallRequirements;

namespace {
using Clock = std::chrono::steady_clock;
constexpr float kPi = 3.14159265358979323846f;
struct PortraitSnapshot
{
  RE::PlayerCharacter* actor;
  RE::TESObjectCELL* cell;
  RE::NiAVObject* model;
  RE::ThirdPersonState* third;
  bool firstPerson;
  bool autoVanity;
  bool freeRotation;
  RE::NiPoint2 rotation;
  RE::NiPoint3 offsetExpected;
  RE::NiPoint3 offsetActual;
  float targetYaw;
  float currentYaw;
  float targetZoom;
  float currentZoom;
  float savedZoom;
  float pitchZoom;
  Clock::time_point began;
  bool live = false;
  Clock::time_point refreshed = Clock::now();
};
std::optional<PortraitSnapshot> portrait;

struct RoomCameraLease
{
  std::string session;
  RE::PlayerCharacter* actor;
  RE::TESObjectCELL* cell;
  RE::PlayerCamera* camera;
  RE::FreeCameraState* free;
  RE::BSTSmartPointer<RE::TESCameraState> previous;
  RE::NiPoint3 origin;
  bool inputEnabled;
  Clock::time_point refreshed;
};
std::optional<RoomCameraLease> roomCamera;
constexpr float kRoomCameraRadius = 4096.f;

bool SafeRoomCamera(RE::PlayerCamera* camera, RE::PlayerCharacter* actor)
{
  auto* ui = RE::UI::GetSingleton();
  const auto* cell = actor ? actor->GetParentCell() : nullptr;
  return camera && actor && ui && cell && cell->IsInteriorCell() && actor->Get3D() &&
    camera->cameraTarget.get().get() == actor && !actor->IsDead() &&
    !actor->IsInCombat() && !actor->GetOccupiedFurniture() &&
    !actor->AsActorState()->IsWeaponDrawn() && !ui->IsMenuOpen("Main Menu") &&
    !ui->IsMenuOpen("Loading Menu") && !ui->IsMenuOpen("RaceSex Menu") &&
    BrowserApi::HasInputFocus();
}


RE::ThirdPersonState* ThirdPerson(RE::PlayerCamera* camera)
{
  if (!camera) return nullptr;
  return static_cast<RE::ThirdPersonState*>(camera->cameraStates[RE::CameraState::kThirdPerson].get());
}

bool SameScene(RE::PlayerCharacter* actor)
{
  return portrait && actor == portrait->actor && actor &&
    actor->GetParentCell() == portrait->cell;
}

bool SafePortrait(RE::PlayerCamera* camera, RE::PlayerCharacter* actor)
{
  auto ui = RE::UI::GetSingleton();
  return camera && actor && ui && actor->Get3D() && actor->GetParentCell() &&
    !ui->IsMenuOpen("Main Menu") && !ui->IsMenuOpen("Loading Menu") &&
    !ui->IsMenuOpen("RaceSex Menu") && !actor->IsDead() && !actor->IsInCombat() &&
    !actor->AsActorState()->IsWeaponDrawn() && camera->cameraTarget.get().get() == actor &&
    BrowserApi::HasInputFocus();
}
}

// The lease restores only fields the portrait owns. It never writes actor
// position, facing, rotation, input flags, camera target or gameplay FOV.
void CameraApi::ClearCharacterPortrait(bool restoreMode)
{
  if (!portrait) return;
  const auto saved = *portrait;
  auto* camera = RE::PlayerCamera::GetSingleton();
  auto* actor = RE::PlayerCharacter::GetSingleton();
  const bool same = actor && actor == saved.actor && camera && ThirdPerson(camera) == saved.third;
  const bool sameCell = same && actor->GetParentCell() == saved.cell;
  portrait.reset();
  if (!same) return;
  auto* state = saved.third;
  state->freeRotationEnabled = saved.freeRotation;
  state->freeRotation = saved.rotation;
  state->posOffsetExpected = saved.offsetExpected;
  state->posOffsetActual = saved.offsetActual;
  state->targetYaw = saved.targetYaw;
  state->currentYaw = saved.currentYaw;
  state->targetZoomOffset = saved.targetZoom;
  state->currentZoomOffset = saved.currentZoom;
  state->savedZoomOffset = saved.savedZoom;
  state->pitchZoomOffset = saved.pitchZoom;
  camera->allowAutoVanityMode = saved.autoVanity;
  // Never replace a furniture, mount, kill or other camera transition.
  if (restoreMode && sameCell && saved.firstPerson && camera->IsInThirdPerson()) {
    camera->ForceFirstPerson();
  }
}

Napi::Value CameraApi::SetCharacterPortraitCamera(const Napi::CallbackInfo& info)
{
  auto answer = [&](const char* value) { return Napi::String::New(info.Env(), value); };
  if (info[0].IsNull()) {
    ClearCharacterPortrait();
    return answer("closed");
  }
  const auto yaw = NapiHelper::ExtractDouble(info[0], "angle");
  if (!std::isfinite(yaw) || std::abs(yaw) > 2.0 * kPi) {
    ClearCharacterPortrait();
    return answer("unavailable");
  }
  // The interior editor and portrait never own the camera at the same time.
  if (roomCamera) return answer("unavailable");
  // The pinned third-person state layout describes SE/AE, not VR.
  if (REL::Module::IsVR()) return answer("unavailable");
  auto* camera = RE::PlayerCamera::GetSingleton();
  auto* actor = RE::PlayerCharacter::GetSingleton();
  if (!SafePortrait(camera, actor)) {
    ClearCharacterPortrait();
    return answer("unavailable");
  }
  auto* state = ThirdPerson(camera);
  if (!state || (portrait && (!SameScene(actor) || portrait->third != state ||
      (portrait->model && actor->Get3D(false) != portrait->model)))) {
    ClearCharacterPortrait();
    return answer("unavailable");
  }
  if (!portrait) {
    if (!camera->IsInFirstPerson() && !camera->IsInThirdPerson()) return answer("unavailable");
    portrait = PortraitSnapshot{actor, actor->GetParentCell(), actor->Get3D(false), state,
      camera->IsInFirstPerson(), camera->allowAutoVanityMode,
      state->freeRotationEnabled, state->freeRotation, state->posOffsetExpected,
      state->posOffsetActual, state->targetYaw, state->currentYaw,
      state->targetZoomOffset, state->currentZoomOffset, state->savedZoomOffset,
      state->pitchZoomOffset, Clock::now()};
    if (portrait->firstPerson && !camera->ForceThirdPerson()) {
      ClearCharacterPortrait(false);
      return answer("unavailable");
    }
  }
  if (!camera->IsInThirdPerson()) {
    if (!portrait->live && (camera->IsInFirstPerson() ||
          camera->currentState == camera->cameraStates[RE::CameraState::kPCTransition]) &&
        Clock::now() - portrait->began < std::chrono::seconds(2))
      return answer("pending");
    ClearCharacterPortrait(false);
    return answer("unavailable");
  }
  camera->allowAutoVanityMode = false;
  state->freeRotationEnabled = true;
  state->currentYaw = actor->GetAngleZ();
  state->targetYaw = state->currentYaw;
  state->freeRotation.x = static_cast<float>(yaw);
  state->freeRotation.y = 0.0f;
  // Keep the character near the left half of the viewport; the facts card
  // covers the right. The model height allows small races the same framing.
  const auto height = actor->GetHeight();
  const float across = std::isfinite(height) && height>0.0f ? std::clamp(height*0.55f,25.0f,100.0f) : 70.0f;
  state->posOffsetExpected = {across, 0.0f, 0.0f};
  state->posOffsetActual = state->posOffsetExpected;
  state->targetZoomOffset = 0.75f;
  state->currentZoomOffset = state->targetZoomOffset;
  if (!portrait->model) portrait->model = actor->Get3D(false);
  portrait->live = true;
  portrait->refreshed = Clock::now();
  return answer("live");
}

// If the page or its plugin vanishes without a close message, expire the
// lease without waiting on a new JavaScript callback. This runs in update.
void CameraApi::CheckCharacterPortrait()
{
  CheckRoomCamera();
  if (!portrait) return;
  if (Clock::now() - portrait->refreshed > std::chrono::seconds(3) ||
      !BrowserApi::HasInputFocus()) {
    ClearCharacterPortrait();
  }
}

// The experimental designer camera is a lease over the currently loaded room.
// It never changes the local actor or shifts the world, and the browser owns
// input. No gamemode activates this API until its renderer and controls have
// been verified in a real game.
void CameraApi::ClearRoomCamera(bool restoreMode)
{
  if (!roomCamera) return;
  auto saved = std::move(*roomCamera);
  roomCamera.reset();
  auto* camera = RE::PlayerCamera::GetSingleton();
  auto* actor = RE::PlayerCharacter::GetSingleton();
  if (camera != saved.camera || !camera ||
      camera->cameraStates[RE::CameraStates::kFree].get() != saved.free) return;
  saved.free->SetInputEventHandlingEnabled(saved.inputEnabled);
  if (camera->IsInFreeCameraMode()) {
    // A load/title transition must not restore the previous scene's camera.
    // Exit our free camera if still active; only a same-room normal close can
    // restore the exact old first/third-person state.
    camera->ToggleFreeCameraMode(false);
    if (restoreMode && actor == saved.actor && actor &&
        actor->GetParentCell() == saved.cell && saved.previous) {
      camera->SetState(saved.previous.get());
    }
  }
}

void CameraApi::CheckRoomCamera()
{
  if (!roomCamera) return;
  auto* camera = RE::PlayerCamera::GetSingleton();
  auto* actor = RE::PlayerCharacter::GetSingleton();
  if (Clock::now() - roomCamera->refreshed > std::chrono::seconds(2) ||
      camera != roomCamera->camera || actor != roomCamera->actor ||
      !SafeRoomCamera(camera, actor) || actor->GetParentCell() != roomCamera->cell ||
      !camera->IsInFreeCameraMode()) {
    ClearRoomCamera();
  }
}

Napi::Value CameraApi::SetExperimentalRoomCamera(const Napi::CallbackInfo& info)
{
  auto answer = [&](const char* value) { return Napi::String::New(info.Env(), value); };
  if (!g_nativeCallRequirements.vm) return answer("unavailable");
  const auto session = NapiHelper::ExtractString(info[0], "sessionId");
  const auto action = NapiHelper::ExtractString(info[1], "action");
  if (session.empty() || session.size() > 64 ||
      (action != "begin" && action != "frame" && action != "end")) return answer("unavailable");
  if (action == "end") {
    if (roomCamera && roomCamera->session == session) ClearRoomCamera();
    return answer("closed");
  }
  // The camera-state offsets describe desktop SE/AE only.
  if (REL::Module::IsVR() || portrait) return answer("unavailable");
  auto* camera = RE::PlayerCamera::GetSingleton();
  auto* actor = RE::PlayerCharacter::GetSingleton();
  CheckRoomCamera();
  if (!SafeRoomCamera(camera, actor)) return answer("unavailable");
  // The caller supplies only a bounded offset relative to the actor at entry,
  // never a location, a scene ID or an arbitrary free camera target.
  const auto dx = NapiHelper::ExtractDouble(info[2], "offsetX");
  const auto dy = NapiHelper::ExtractDouble(info[3], "offsetY");
  const auto dz = NapiHelper::ExtractDouble(info[4], "offsetZ");
  const auto yaw = NapiHelper::ExtractDouble(info[5], "yaw");
  const auto pitch = NapiHelper::ExtractDouble(info[6], "pitch");
  if (!std::isfinite(dx) || !std::isfinite(dy) || !std::isfinite(dz) ||
      !std::isfinite(yaw) || !std::isfinite(pitch) || std::abs(yaw) > 2 * kPi ||
      std::abs(pitch) > kPi / 2 || std::hypot(dx, dy, dz) > kRoomCameraRadius) return answer("unavailable");
  if (action == "begin" && !roomCamera) {
    if (!camera->IsInFirstPerson() && !camera->IsInThirdPerson()) return answer("unavailable");
    auto* free = static_cast<RE::FreeCameraState*>(camera->cameraStates[RE::CameraStates::kFree].get());
    if (!free) return answer("unavailable");
    const auto origin = actor->GetPosition();
    if (!std::isfinite(origin.x) || !std::isfinite(origin.y) || !std::isfinite(origin.z)) return answer("unavailable");
    roomCamera = RoomCameraLease{session, actor, actor->GetParentCell(), camera, free,
      camera->currentState, origin, free->IsInputEventHandlingEnabled(), Clock::now()};
    camera->ToggleFreeCameraMode(false);
    if (!camera->IsInFreeCameraMode()) {
      roomCamera.reset();
      return answer("unavailable");
    }
    free->SetInputEventHandlingEnabled(false);
  }
  if (!roomCamera || roomCamera->session != session || !camera->IsInFreeCameraMode()) return answer("unavailable");
  roomCamera->free->translation = roomCamera->origin + RE::NiPoint3(
    static_cast<float>(dx), static_cast<float>(dy), static_cast<float>(dz));
  // Free camera state uses radians. Rotation is camera-only.
  roomCamera->free->rotation.x = static_cast<float>(pitch);
  roomCamera->free->rotation.y = static_cast<float>(yaw);
  roomCamera->refreshed = Clock::now();
  return answer("live");
}
