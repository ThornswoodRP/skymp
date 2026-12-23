#include "CameraApi.h"
#include "CameraFov.h"
#include "BrowserApi.h"
#include "CallNativeApi.h"
#include "PortraitFrame.h"
#include "SkyrimPlatform.h"
#include <atomic>
#include <array>
#include <RE/B/BSMultiBoundNode.h>
#include <RE/B/BSFadeNode.h>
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

extern CallNativeApi::NativeCallRequirements g_nativeCallRequirements;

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
  // Thornswood #9329: the hole of the page the character stands in, the pose
  // that puts them there, and whether the last frame drew them in it.
  std::optional<PortraitFrame::Hole> hole;
  PortraitFrame::Pose pose;
  bool settled = false;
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
// Preview state belongs exclusively to the SKSE game-task thread. Invalidate
// queued requests before a camera lease closes, even if the browser disappears.
std::atomic<uint64_t> roomGeneration{0};
std::atomic<bool> previewPending{false};
bool SafeRoomCamera(RE::PlayerCamera*, RE::PlayerCharacter*);
struct RoomPreview {
  uint64_t generation = 0;
  uint32_t base = 0;
  RE::NiPointer<RE::NiNode> parent;
  RE::NiPointer<RE::NiAVObject> node;
};
RoomPreview roomPreview;

void ClearPreviewOnGameTask(uint64_t generation)
{
  if (!roomPreview.node || roomPreview.generation > generation) return;
  if (roomPreview.node->parent == roomPreview.parent.get()) {
    roomPreview.parent->DetachChild(roomPreview.node.get());
  }
  roomPreview = {};
}

void InvalidatePreview()
{
  const auto generation = roomGeneration.fetch_add(1);
  if (auto* tasks = SKSE::GetTaskInterface()) {
    tasks->AddTask([generation]() { ClearPreviewOnGameTask(generation); });
  }
}

// Clones are render-only: no collision, no reference userdata, and no
// Papyrus identity. Never attach the model database's shared node itself.
void StripPreviewCollision(RE::NiAVObject* node)
{
  node->collisionObject = nullptr;
  node->SetUserData(nullptr);
  node->SetAppCulled(false);
  node->fadeAmount=1.f;
  node->GetFlags().set(RE::NiAVObject::Flag::kIgnoreFade);
  if (auto* fade=node->AsFadeNode()) fade->GetRuntimeData().currentFade=1.f;
  if (auto* group = node->AsNode()) {
    for (const auto& child : group->GetChildren()) {
      if (child) StripPreviewCollision(child.get());
    }
  }
}

const char* FurnitureModel(uint32_t baseId)
{
  auto* form = RE::TESForm::LookupByID(baseId);
  if (!form || form->IsDeleted()) return nullptr;
  if (auto* furniture = form->As<RE::TESFurniture>()) return furniture->GetModel();
  if (auto* container = form->As<RE::TESObjectCONT>()) return container->GetModel();
  if (auto* object = form->As<RE::TESObjectSTAT>()) return object->GetModel();
  return nullptr;
}

struct PreviewRequest {
  uint64_t generation;
  uint32_t cell;
  uint32_t base;
  bool ray;
  float x, y, angle;
  RE::NiPoint3 position, origin;
};
struct PreviewResult { const char* status; RE::NiPoint3 position{}; uint32_t target = 0; };
struct RoomRayHit { RE::NiPoint3 position; uint32_t target; };

std::optional<RoomRayHit> RoomRay(RE::TESObjectCELL& cell, float x, float y)
{
  auto* camera = RE::Main::WorldRootCamera();
  if (!camera) return std::nullopt;
  // Calibrate the active projection from its own camera basis. This avoids
  // assuming a particular Havok/NetImmerse axis or matrix storage convention.
  const auto from = camera->world.translate;
  const auto project = [&](const RE::NiPoint3& point, float& px, float& py) {
    float depth = 0.f;
    RE::NiCamera::WorldPtToScreenPt3(camera->GetRuntimeData().worldToCam,
      camera->GetRuntimeData2().port, point, px, py, depth, 1.f);
    return depth > 0.f && std::isfinite(px) && std::isfinite(py);
  };
  const std::array<RE::NiPoint3,3> axes{RE::NiPoint3(1,0,0), RE::NiPoint3(0,1,0), RE::NiPoint3(0,0,1)};
  RE::NiPoint3 forward, u, v;
  float best = .001f, centerX = 0.f, centerY = 0.f;
  for (size_t i=0; i<axes.size(); ++i) for (const float sign : {1.f,-1.f}) {
    const auto candidate = camera->world.rotate * axes[i] * sign;
    float px, py;
    if (!project(from + candidate*128.f, px, py)) continue;
    const float error = (px-.5f)*(px-.5f)+(py-.5f)*(py-.5f);
    if (error < best) {
      best=error; forward=candidate; centerX=px;centerY=py;
      u=camera->world.rotate*axes[(i+1)%3]; v=camera->world.rotate*axes[(i+2)%3];
    }
  }
  if (forward.Length() < .001f) return std::nullopt;
  float ux, uy, vx, vy;
  const auto center = from + forward*128.f;
  if (!project(center+u*128.f,ux,uy) || !project(center+v*128.f,vx,vy)) return std::nullopt;
  ux-=centerX;uy-=centerY;vx-=centerX;vy-=centerY;
  const float determinant=ux*vy-uy*vx;
  if (!std::isfinite(determinant) || std::abs(determinant)<.00001f) return std::nullopt;
  x-=centerX;y=1.f-y-centerY;
  auto direction=forward+u*((x*vy-y*vx)/determinant)+v*((ux*y-uy*x)/determinant);
  const float length=direction.Length();
  if (!std::isfinite(length) || length<.00001f) return std::nullopt;
  const auto to = from + direction*(kRoomCameraRadius/length);
  RE::NiPointer<RE::bhkWorld> world{cell.GetbhkWorld()};
  if (!world) return std::nullopt;
  RE::BSReadLockGuard lock(world->worldLock);
  const auto* havok = world->GetWorld1();
  if (!cell.IsAttached() || !havok || !havok->broadPhase ||
      !havok->collisionFilter || !havok->collisionDispatcher) return std::nullopt;
  const auto scale = RE::bhkWorld::GetWorldScale();
  RE::hkpWorldRayCastInput input{};
  RE::hkpWorldRayCastOutput output{};
  input.from = RE::hkVector4(from.x*scale, from.y*scale, from.z*scale, 0.f);
  input.to = RE::hkVector4(to.x*scale, to.y*scale, to.z*scale, 0.f);
  input.filterInfo = static_cast<uint32_t>(RE::COL_LAYER::kLOS);
  input.enableShapeCollectionFilter = true;
  output.Reset();
  havok->CastRay(input, output);
  if (!output.HasHit() || !std::isfinite(output.hitFraction) ||
      output.hitFraction < 0.f || output.hitFraction > 1.f) return std::nullopt;
  uint32_t target=0;
  if (auto* owner=output.rootCollidable->GetOwner<RE::hkpWorldObject>())
    if (auto* ref=owner->GetUserData()) target=ref->GetFormID();
  return RoomRayHit{from + (to - from)*output.hitFraction,target};
}

// Portal interiors render through the bound room branches; a preview attached
// to the loose cell root can disappear behind a portal traversal.
RE::NiNode* FindPreviewRoom(RE::NiNode* group, const RE::NiPoint3& point, bool& bounded, unsigned depth=0)
{
  if (auto* room=group->AsMultiBoundNode(); room && room->GetMultiBoundRoom()) {
    bounded=true;
    return room->QPointWithin(point)?room:nullptr;
  }
  if (depth>=4 || group->AsFadeNode()) return nullptr;
  for (const auto& child:group->GetChildren()) {
    if (auto* node=child?child->AsNode():nullptr) {
      if (auto* room=FindPreviewRoom(node,point,bounded,depth+1)) return room;
    }
  }
  return nullptr;
}

PreviewResult PreviewOnGameTask(const PreviewRequest& request)
{
  if (request.generation != roomGeneration.load()) return {"closed"};
  auto* actor = RE::PlayerCharacter::GetSingleton();
  auto* camera = RE::PlayerCamera::GetSingleton();
  auto* cell = actor ? actor->GetParentCell() : nullptr;
  if (!SafeRoomCamera(camera, actor) || !camera->IsInFreeCameraMode() ||
      !cell || cell->GetFormID() != request.cell || !cell->IsAttached()) {
    ClearPreviewOnGameTask(request.generation);
    return {"unavailable"};
  }
  auto position = request.position;
  uint32_t target=0;
  if (request.ray) {
    const auto hit = RoomRay(*cell, request.x, request.y);
    if (!hit) return {"no-hit"};
    position = hit->position; target=hit->target;
  }
  if (!std::isfinite(position.x) || !std::isfinite(position.y) ||
      !std::isfinite(position.z) || request.origin.GetDistance(position) > kRoomCameraRadius)
    return {"unavailable"};
  if (!request.base) {
    ClearPreviewOnGameTask(request.generation);
    return {"hit", position, target};
  }
  auto* data = cell->GetRuntimeData().loadedData;
  auto* scene = data ? data->cell3D.get() : nullptr;
  if (!scene) return {"unavailable"};
  bool bounded=false;
  auto* parent=FindPreviewRoom(scene,position,bounded);
  if (!parent && data->portalGraph && bounded) return {"unavailable"};
  if (!parent) parent=scene;
  if (roomPreview.base != request.base || roomPreview.parent.get() != parent ||
      roomPreview.generation != request.generation || !roomPreview.node) {
    ClearPreviewOnGameTask(request.generation);
    auto model = FurnitureModel(request.base);
    RE::NiPointer<RE::NiNode> source;
    if (!model || !*model || RE::BSModelDB::Demand(model, source, {}) != RE::BSResource::ErrorCode::kNone || !source)
      return {"model-unavailable"};
    RE::NiPointer<RE::NiAVObject> node{source->Clone()};
    if (!node || node.get() == source.get() || node->parent) return {"model-unavailable"};
    StripPreviewCollision(node.get());
    roomPreview = {request.generation, request.base, RE::NiPointer<RE::NiNode>{parent}, node};
    parent->AttachChild(node.get());
  }
  RE::NiTransform transform;
  transform.translate = position;
  transform.rotate.SetEulerAnglesXYZ(0.f, 0.f, request.angle * kPi / 180.f);
  roomPreview.node->local = parent->world.Invert() * transform;
  RE::NiUpdateData update{};
  update.flags = RE::NiUpdateData::Flag::kDisableCollision;
  roomPreview.node->Update(update);
  return {"preview", position, target};
}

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

namespace {
// Where the last frame drew the character's feet and head, y from the top.
std::optional<PortraitFrame::Seen> SeenOnScreen(RE::NiCamera* view,
                                                RE::PlayerCharacter* actor)
{
  const auto project = [&](RE::NiPoint3 point, float& x, float& y) {
    float depth = 0.f;
    RE::NiCamera::WorldPtToScreenPt3(view->GetRuntimeData().worldToCam,
      view->GetRuntimeData2().port, point, x, y, depth, 1.f);
    y = 1.f - y;
    return depth > 0.f;
  };
  PortraitFrame::Seen seen;
  float headX = 0.f;
  const auto feet = actor->GetPosition();
  if (!project(feet, seen.x, seen.feet) ||
      !project({ feet.x, feet.y, feet.z + actor->GetHeight() }, headX, seen.head))
    return std::nullopt;
  seen.x = (seen.x + headX) / 2;
  return seen;
}

float VanityDistance(const char* name, float otherwise)
{
  auto* settings = RE::INISettingCollection::GetSingleton();
  auto* setting = settings ? settings->GetSetting(name) : nullptr;
  return setting ? setting->GetFloat() : otherwise;
}

// The next pose that puts the character in the hole (PortraitFrame.h).
void FramePortrait(RE::PlayerCharacter* actor)
{
  auto* view = RE::Main::WorldRootCamera();
  const auto seen = view ? SeenOnScreen(view, actor) : std::nullopt;
  portrait->settled = seen && PortraitFrame::Settled(*portrait->hole, *seen);
  if (!seen) return;
  const auto* screen = RE::BSGraphics::State::GetSingleton();
  if (!screen || !screen->screenWidth || !screen->screenHeight) return;
  const float range = VanityDistance("fVanityModeMaxDist:Camera", 600.f) -
    VanityDistance("fVanityModeMinDist:Camera", 150.f);
  portrait->pose = PortraitFrame::Next(portrait->pose, *portrait->hole, *seen,
    actor->GetHeight(), view->world.translate.GetDistance(actor->GetPosition()), range,
    static_cast<float>(screen->screenWidth) / static_cast<float>(screen->screenHeight));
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
  std::optional<PortraitFrame::Hole> hole;
  if (info.Length() > 1 && !info[1].IsUndefined()) {
    hole = PortraitFrame::Hole{
      static_cast<float>(NapiHelper::ExtractDouble(info[1], "x")),
      static_cast<float>(NapiHelper::ExtractDouble(info[2], "y")),
      static_cast<float>(NapiHelper::ExtractDouble(info[3], "width")),
      static_cast<float>(NapiHelper::ExtractDouble(info[4], "height")) };
    if (!PortraitFrame::IsValid(*hole)) {
      ClearCharacterPortrait();
      return answer("unavailable");
    }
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
  portrait->hole = hole;
  if (hole) {
    if (portrait->live) FramePortrait(actor);
    state->posOffsetExpected = { portrait->pose.across, 0.0f, portrait->pose.up };
    state->posOffsetActual = state->posOffsetExpected;
    state->targetZoomOffset = portrait->pose.zoom;
    state->currentZoomOffset = state->targetZoomOffset;
    if (!portrait->model) portrait->model = actor->Get3D(false);
    portrait->live = true;
    portrait->refreshed = Clock::now();
    return answer("live");
  }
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

// Thornswood #9329: keeps the picture in the hole on this machine, as
// Data/Platform/thornswood-portrait-<profile>.jpg, for when the game cannot
// show the character. Only once they stand in the hole; the frame after this
// call writes it, before the page is drawn over it (DX11RenderHandler).
Napi::Value CameraApi::SaveCharacterPortrait(const Napi::CallbackInfo& info)
{
  const auto profile = NapiHelper::ExtractUInt32(info[0], "profile");
  const bool ready = portrait && portrait->live && portrait->hole && portrait->settled;
  if (ready) {
    const auto& hole = *portrait->hole;
    CEFUtils::DX11RenderHandler::Portrait().Ask(
      { hole.x - hole.width / 2, hole.y - hole.height / 2, hole.width, hole.height,
        L"Data/Platform/thornswood-portrait-" + std::to_wstring(profile) + L".jpg" });
  }
  return Napi::Boolean::New(info.Env(), ready);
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
bool loadedObservationActive() { return loadedObservation.has_value() || stageControls.has_value(); }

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
  ClearRoomCamera();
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

// The experimental designer camera is a lease over the currently loaded room.
// It never changes the local actor or shifts the world, and the browser owns
// input. No gamemode activates this API until its renderer and controls have
// been verified in a real game.
void CameraApi::ClearRoomCamera(bool restoreMode)
{
  if (!roomCamera) return;
  auto saved = std::move(*roomCamera);
  roomCamera.reset();
  InvalidatePreview();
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
  if (REL::Module::IsVR() || portrait || loadedObservationActive()) return answer("unavailable");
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
    roomGeneration.fetch_add(1);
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


Napi::Value CameraApi::UpdateRoomPreview(const Napi::CallbackInfo& info)
{
  if (!g_nativeCallRequirements.vm) throw std::runtime_error("Room preview requires the update context");
  const auto session = NapiHelper::ExtractString(info[0], "sessionId");
  const auto action = NapiHelper::ExtractString(info[1], "action");
  if (!roomCamera || roomCamera->session != session ||
      (action != "ray" && action != "preview" && action != "clear"))
    throw std::runtime_error("No active room camera lease");
  const auto base = NapiHelper::ExtractUInt32(info[2], "baseId");
  const auto x = NapiHelper::ExtractDouble(info[3], "screenX");
  const auto y = NapiHelper::ExtractDouble(info[4], "screenY");
  const auto values = NapiHelper::ExtractNiPoint3(info[5], "position");
  const auto angle = NapiHelper::ExtractDouble(info[6], "angle");
  if (!std::isfinite(x) || !std::isfinite(y) || x < 0 || x > 1 || y < 0 || y > 1 ||
      !std::isfinite(angle) || std::abs(angle) > 360.f)
    throw std::runtime_error("Invalid room preview request");
  auto* tasks = SKSE::GetTaskInterface();
  if (!tasks || previewPending.exchange(true)) throw std::runtime_error("Room preview task is busy");
  const auto deferred = Napi::Promise::Deferred::New(info.Env());
  const PreviewRequest request{roomGeneration.load(), roomCamera->cell->GetFormID(),
    action == "clear" ? 0u : base, action == "ray", static_cast<float>(x), static_cast<float>(y),
    static_cast<float>(angle), {values[0], values[1], values[2]}, roomCamera->origin};
  const auto caller = GetCurrentThreadId();
  const auto requestedAt = Clock::now();
  try {
    tasks->AddTask([deferred, request, action, caller, requestedAt]() {
      PreviewResult result{"unavailable"};
      try {
        if (caller == GetCurrentThreadId()) throw std::runtime_error("Room preview did not reach the game task thread");
        if (Clock::now()-requestedAt > std::chrono::seconds(2)) result = {"closed"};
        else if (action == "clear") {
          ClearPreviewOnGameTask(request.generation);
          result = {"closed"};
        } else result = PreviewOnGameTask(request);
      } catch (const std::exception& error) {
        spdlog::warn("Designer preview: {}", error.what());
        ClearPreviewOnGameTask(request.generation);
      }
      SkyrimPlatform::GetSingleton()->AddUpdateTask([deferred, result](Napi::Env env) {
        if (static_cast<napi_env>(env) != static_cast<napi_env>(deferred.Env())) return;
        auto value = Napi::Object::New(env);
        value.Set("status", result.status);
        value.Set("target", result.target);
        auto pos = Napi::Array::New(env, 3);
        pos.Set(uint32_t(0), result.position.x); pos.Set(uint32_t(1), result.position.y); pos.Set(uint32_t(2), result.position.z);
        value.Set("position", pos);
        deferred.Resolve(value);
      });
      previewPending.store(false);
    });
    return deferred.Promise();
  } catch (...) { previewPending.store(false); throw; }
}
