#include "CameraApi.h"
#include "CameraFov.h"
#include "BrowserApi.h"
#include <algorithm>
#include <array>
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

namespace {
bool loadedObservationActive();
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
  if (loadedObservationActive()) return answer("unavailable");
  const auto yaw = NapiHelper::ExtractDouble(info[0], "angle");
  if (!std::isfinite(yaw) || std::abs(yaw) > 2.0 * kPi) {
    ClearCharacterPortrait();
    return answer("unavailable");
  }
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
  if (!portrait) return;
  if (Clock::now() - portrait->refreshed > std::chrono::seconds(3) ||
      !BrowserApi::HasInputFocus()) {
    ClearCharacterPortrait();
  }
}

namespace {
using ControlFlag = RE::ControlMap::UEFlag;
constexpr std::array<ControlFlag, 9> kObservationControls = {
  ControlFlag::kMovement, ControlFlag::kLooking, ControlFlag::kActivate,
  ControlFlag::kFighting, ControlFlag::kSneaking, ControlFlag::kJumping,
  ControlFlag::kPOVSwitch, ControlFlag::kWheelZoom, ControlFlag::kVATS
};
struct LoadedObservation {
  RE::ActorHandle owner, target;
  RE::TESObjectCELL* ownerCell;
  std::array<bool, kObservationControls.size()> controls;
  bool firstPerson;
  bool autoVanity;
  RE::NiPoint3 origin;
  Clock::time_point began;
  Clock::time_point refreshed;
};
std::optional<LoadedObservation> loadedObservation;
std::optional<std::array<bool, kObservationControls.size()>> stageControls;
void ApplyObservationStageControls()
{
  if (!stageControls) return;
  if (auto* controls=RE::ControlMap::GetSingleton())
    for(auto flag:kObservationControls) controls->ToggleControls(flag,false);
}
bool loadedObservationActive() { return loadedObservation.has_value(); }

bool ObservationSafe(RE::PlayerCamera* camera, RE::Actor* owner, RE::Actor* target)
{
  auto* ui = RE::UI::GetSingleton();
  return camera && ui && owner && target && owner != target &&
    owner->Is3DLoaded() && target->Is3DLoaded() &&
    owner->GetParentCell() && target->GetParentCell() &&
    owner->GetParentCell()->IsAttached() && target->GetParentCell()->IsAttached() &&
    (owner->GetWorldspace() ? owner->GetWorldspace() == target->GetWorldspace() :
                             owner->GetParentCell() == target->GetParentCell()) &&
    !owner->IsDead() && !target->IsDead() && !owner->IsInCombat() &&
    !owner->AsActorState()->IsWeaponDrawn() && BrowserApi::HasInputFocus() &&
    !ui->IsMenuOpen("Loading Menu") && !ui->IsMenuOpen("Main Menu") &&
    !ui->IsMenuOpen("RaceSex Menu") && !ui->IsMenuOpen("Journal Menu");
}

bool OriginStable(RE::Actor* owner, const LoadedObservation& state)
{
  const auto pos = owner->GetPosition();
  const auto dx = pos.x - state.origin.x, dy = pos.y - state.origin.y, dz = pos.z - state.origin.z;
  return owner->GetParentCell() == state.ownerCell && dx*dx + dy*dy + dz*dz <= 25.f*25.f;
}
}

// This camera owns no scene, actor or reference. It watches an already
// replicated actor in the loaded scene, then gives the camera back.
void CameraApi::ClearLoadedObservation(bool restoreMode)
{
  if (!loadedObservation) return;
  auto state = *loadedObservation;
  loadedObservation.reset();
  auto* camera = RE::PlayerCamera::GetSingleton();
  auto* owner = RE::PlayerCharacter::GetSingleton();
  auto* controls = RE::ControlMap::GetSingleton();
  if (controls && !stageControls) {
    for (size_t i = 0; i < kObservationControls.size(); ++i)
      if (state.controls[i]) controls->ToggleControls(kObservationControls[i], true);
  }
  if (!camera || !owner || state.owner.get().get() != owner) return;
  const bool ownsTarget = camera->cameraTarget == state.target;
  if (ownsTarget) camera->cameraTarget = owner;
  camera->allowAutoVanityMode = state.autoVanity;
  if (ownsTarget && restoreMode && state.firstPerson && camera->IsInThirdPerson() &&
      owner->GetParentCell() == state.ownerCell) camera->ForceFirstPerson();
}

void CameraApi::CheckLoadedObservation()
{
  ApplyObservationStageControls();
  if (!loadedObservation) return;
  auto* camera = RE::PlayerCamera::GetSingleton();
  auto* owner = RE::PlayerCharacter::GetSingleton();
  auto target = loadedObservation->target.get();
  const auto now = Clock::now();
  if (!ObservationSafe(camera, owner, target.get()) ||
      loadedObservation->owner.get().get() != owner ||
      !OriginStable(owner, *loadedObservation) ||
      camera->cameraTarget != loadedObservation->target ||
      now - loadedObservation->refreshed >= std::chrono::seconds(3) ||
      (!camera->IsInThirdPerson() &&
       (now - loadedObservation->began >= std::chrono::seconds(2) ||
        (!camera->IsInFirstPerson() && camera->currentState != camera->cameraStates[RE::CameraState::kPCTransition])))) {
    ClearLoadedObservation();
    return;
  }
  auto* controls = RE::ControlMap::GetSingleton();
  if (!controls) { ClearLoadedObservation(); return; }
  // If another menu/state takes the control map while observing, end the
  // lease instead of competing with it or continually toggling flags.
  for (auto flag : kObservationControls) {
    if (controls->AreControlsEnabled(flag)) { ClearLoadedObservation(); return; }
  }
}

Napi::Value CameraApi::ObserveLoadedActor(const Napi::CallbackInfo& info)
{
  auto answer = [&](bool value) { return Napi::Boolean::New(info.Env(), value); };
  if (info[0].IsNull()) { ClearLoadedObservation(); return answer(true); }
  const bool begin = info.Length() > 1 && info[1].IsBoolean() && info[1].As<Napi::Boolean>().Value();
  if (REL::Module::IsVR()) return answer(false);
  const auto id = NapiHelper::ExtractUInt32(info[0], "localActorId");
  if (id < 0xff000000u) return answer(false);
  auto* camera = RE::PlayerCamera::GetSingleton();
  auto* owner = RE::PlayerCharacter::GetSingleton();
  auto* controls = RE::ControlMap::GetSingleton();
  auto* target = RE::TESForm::LookupByID<RE::Actor>(id);
  if (loadedObservation) {
    if (begin) return answer(false);
    CheckLoadedObservation();
    if (!loadedObservation || loadedObservation->target.get().get() != target) {
      ClearLoadedObservation(); return answer(false);
    }
    loadedObservation->refreshed = Clock::now();
    return answer(true);
  }
  if (!begin) return answer(false);
  ClearCharacterPortrait();
  if (!controls || !ObservationSafe(camera, owner, target) || camera->cameraTarget.get().get() != owner ||
      (!camera->IsInFirstPerson() && !camera->IsInThirdPerson())) return answer(false);
  // Do not borrow a character who already has movement or combat disabled
  // by an injury, furniture, another tool, or a game transition.
  if (!stageControls && (!controls->IsMovementControlsEnabled() || !controls->IsFightingControlsEnabled() ||
      !controls->IsActivateControlsEnabled())) return answer(false);
  std::array<bool, kObservationControls.size()> saved;
  for (size_t i=0; i<kObservationControls.size(); ++i) saved[i] = controls->AreControlsEnabled(kObservationControls[i]);
  const auto now = Clock::now();
  loadedObservation = LoadedObservation{RE::ActorHandle(owner), RE::ActorHandle(target), owner->GetParentCell(), saved,
    camera->IsInFirstPerson(), camera->allowAutoVanityMode, owner->GetPosition(), now, now};
  if (camera->IsInFirstPerson() && !camera->ForceThirdPerson()) { ClearLoadedObservation(false); return answer(false); }
  for (auto flag : kObservationControls) controls->ToggleControls(flag, false);
  camera->allowAutoVanityMode = false;
  camera->cameraTarget = target;
  return answer(true);
}

Napi::Value CameraApi::SetObservationStageControls(const Napi::CallbackInfo& info)
{
  auto answer=[&](bool value){return Napi::Boolean::New(info.Env(),value);};
  const bool enabled=info[0].IsBoolean() && info[0].As<Napi::Boolean>().Value();
  auto* controls=RE::ControlMap::GetSingleton();
  if(!controls||REL::Module::IsVR())return answer(false);
  if(enabled){
    if(stageControls)return answer(true);
    if(!controls->IsMovementControlsEnabled()||!controls->IsFightingControlsEnabled()||!controls->IsActivateControlsEnabled())return answer(false);
    std::array<bool,kObservationControls.size()> saved;
    for(size_t i=0;i<saved.size();++i)saved[i]=controls->AreControlsEnabled(kObservationControls[i]);
    stageControls=saved;ApplyObservationStageControls();return answer(true);
  }
  ClearLoadedObservation();
  if(stageControls){
    for(size_t i=0;i<stageControls->size();++i)if((*stageControls)[i])controls->ToggleControls(kObservationControls[i],true);
    stageControls.reset();
  }
  return answer(true);
}
