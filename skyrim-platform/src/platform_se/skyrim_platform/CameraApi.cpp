#include "CameraApi.h"
#include "CameraFov.h"
#include "BrowserApi.h"
#include "CallNativeApi.h"
#include "PlacementAim.h"
#include "PortraitFrame.h"
#include "SkyrimPlatform.h"
#include <atomic>
#include <array>
#include <RE/B/BSMultiBoundNode.h>
#include <RE/B/BSFadeNode.h>
#include <RE/I/INISettingCollection.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <optional>
#include <vector>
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
CameraFov::Preference fovPreference;

// Read the settings again at each change. These are the two Display entries
// for the world and the arms, not the separate UI field of view.
float* FovSetting(RE::INISettingCollection* ini, const char* key)
{
  auto* entry = ini ? ini->GetSetting(key) : nullptr;
  return entry && entry->GetType() == RE::Setting::Type::kFloat
    ? &entry->data.f
    : nullptr;
}

CameraFov::Lenses FovDefaults()
{
  auto* ini = RE::INISettingCollection::GetSingleton();
  return { FovSetting(ini, "fDefaultWorldFOV:Display"),
           FovSetting(ini, "fDefault1stPersonFOV:Display") };
}

CameraFov::Lenses LiveLenses(RE::PlayerCamera* camera)
{
  if (!camera || !camera->currentState || camera->bowZoomedIn ||
      camera->IsInFreeCameraMode())
    return {};
  return { &camera->worldFOV, &camera->firstPersonFOV };
}
}

void CameraApi::ClearCameraFovPreference()
{
  if (fovPreference.Active())
    fovPreference.Clear(FovDefaults(),
                        LiveLenses(RE::PlayerCamera::GetSingleton()));
}

Napi::Value CameraApi::SetCameraFovPreference(const Napi::CallbackInfo& info)
{
  if (info[0].IsNull()) {
    ClearCameraFovPreference();
    if (fovPreference.Active())
      throw std::runtime_error("The display field of view is unavailable");
    return info.Env().Undefined();
  }

  const auto angle = NapiHelper::ExtractDouble(info[0], "angle");
  if (!CameraFov::IsValid(angle))
    throw InvalidArgumentException("angle", angle);
  auto* camera = RE::PlayerCamera::GetSingleton();
  if (!camera || !camera->currentState)
    throw NullPointerException("camera");
  if (!fovPreference.Set(static_cast<float>(angle), FovDefaults(),
                         LiveLenses(camera)))
    throw std::runtime_error("The display field of view is unavailable");
  return info.Env().Undefined();
}

// A read-only snapshot for the existing opt-in camera trace. Do not change
// the settings or publish any game data from the normal update path.
Napi::Value CameraApi::GetCameraFov(const Napi::CallbackInfo& info)
{
  auto* camera = RE::PlayerCamera::GetSingleton();
  auto defaults = FovDefaults();
  if (!camera || !defaults.world || !defaults.firstPerson)
    return info.Env().Null();
  auto result = Napi::Object::New(info.Env());
  result.Set("world", camera->worldFOV);
  result.Set("firstPerson", camera->firstPersonFOV);
  result.Set("defaultWorld", *defaults.world);
  result.Set("defaultFirstPerson", *defaults.firstPerson);
  return result;
}

extern CallNativeApi::NativeCallRequirements g_nativeCallRequirements;

namespace {
bool loadedObservationActive();
using Clock = std::chrono::steady_clock;
constexpr float kPi = 3.14159265358979323846f;
// The free camera the Character page and the character choice look through
// (Thornswood #9833), a port of the bought character package's preview camera
// (SelectionCameraApi). It is a lease: what was there before comes back in
// ClearCharacterPortrait, however the page went.
struct PortraitSnapshot
{
  RE::PlayerCharacter* actor;
  RE::TESObjectCELL* cell;
  RE::FreeCameraState* free;
  bool firstPerson;
  Clock::time_point began;
  // Set once the free camera is on: the camera it took over from, and whether
  // the free camera answered the mouse and the sticks before.
  RE::BSTSmartPointer<RE::TESCameraState> previous;
  bool inputEnabled = true;
  bool entered = false;
  bool live = false;
  Clock::time_point refreshed = Clock::now();
  // Thornswood #9329: the hole of the page the character stands in, the way
  // the camera looks, the lens the game draws with and whether the last frame
  // drew them in the hole.
  PortraitFrame::Hole hole;
  float zoom = 1.f;
  float yaw = 0.f;
  PortraitFrame::Lens lens;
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

const char* PreviewModel(uint32_t baseId)
{
  auto* form = RE::TESForm::LookupByID(baseId);
  if (!form || form->IsDeleted()) return nullptr;
  if (auto* furniture = form->As<RE::TESFurniture>()) return furniture->GetModel();
  if (auto* container = form->As<RE::TESObjectCONT>()) return container->GetModel();
  if (auto* object = form->As<RE::TESObjectSTAT>()) return object->GetModel();
  if (auto* activator = form->As<RE::TESObjectACTI>()) return activator->GetModel();
  return nullptr;
}

// A picture of this base with no body of its own, or null when it has no
// model to show.
RE::NiPointer<RE::NiAVObject> PreviewClone(uint32_t baseId)
{
  const auto* model = PreviewModel(baseId);
  RE::NiPointer<RE::NiNode> source;
  if (!model || !*model || RE::BSModelDB::Demand(model, source, {}) != RE::BSResource::ErrorCode::kNone || !source)
    return nullptr;
  RE::NiPointer<RE::NiAVObject> node{source->Clone()};
  if (!node || node.get() == source.get() || node->parent) return nullptr;
  StripPreviewCollision(node.get());
  return node;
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
struct RayHit { RE::NiPoint3 position; RE::NiPoint3 normal; uint32_t target; };
struct Sight { RE::NiPoint3 from; RE::NiPoint3 direction; };

// Where the camera is, and the way a point of the screen looks from it.
std::optional<Sight> SightThrough(float x, float y)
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
  return Sight{from, direction/length};
}

// The nearest thing between two points of the loaded world.
std::optional<RayHit> CastRay(RE::TESObjectCELL& cell, const RE::NiPoint3& from, const RE::NiPoint3& to)
{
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
  const auto& normal = output.normal;
  return RayHit{from + (to - from)*output.hitFraction,
    {normal.Dot3(RE::hkVector4(1.f,0.f,0.f,0.f)), normal.Dot3(RE::hkVector4(0.f,1.f,0.f,0.f)),
     normal.Dot3(RE::hkVector4(0.f,0.f,1.f,0.f))}, target};
}

std::optional<RayHit> RoomRay(RE::TESObjectCELL& cell, float x, float y)
{
  const auto sight = SightThrough(x, y);
  if (!sight) return std::nullopt;
  return CastRay(cell, sight->from, sight->from + sight->direction*kRoomCameraRadius);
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
    const auto node = PreviewClone(request.base);
    if (!node) return {"model-unavailable"};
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

/*
  SOMETHING CARRIED IN THE HANDS TO WHERE IT WILL STAND (Thornswood #10727).
  The person keeps their own camera and their feet. What they carry is drawn
  on the ground the middle of the screen points at (PlacementAim.h), turned
  as the page says, as a picture with no body. The thing itself, still
  standing where it was, is not drawn on this machine until the carrying
  ends, and the aim passes through it. The world is not changed: the server
  puts the thing down.

  placement belongs to the update thread, carried to the game task thread.
*/
constexpr size_t kPlacementParts = 8;
constexpr float kPlacementReach = 1024.f;
constexpr float kCarrierHead = 110.f;
struct PlacementPart {
  uint32_t base;
  RE::NiPoint3 offset;
  bool operator==(const PlacementPart& other) const { return base == other.base && offset == other.offset; }
};
struct Placement {
  std::string session;
  RE::PlayerCharacter* actor;
  Clock::time_point refreshed;
};
std::optional<Placement> placement;
struct Carried {
  uint64_t generation = 0;
  std::vector<PlacementPart> parts;
  RE::NiPointer<RE::NiNode> parent;
  RE::NiPointer<RE::NiNode> node;
  std::vector<uint32_t> hiddenIds;
  std::vector<RE::ObjectRefHandle> hidden;
};
Carried carried;
std::atomic<uint64_t> placementGeneration{0};
std::atomic<bool> placementPending{false};
struct PlacementRequest {
  uint64_t generation;
  std::vector<PlacementPart> parts;
  std::vector<uint32_t> hidden;
  float angle, reach;
};

void DetachCarried()
{
  if (carried.node && carried.node->parent && carried.node->parent == carried.parent.get())
    carried.parent->DetachChild(carried.node.get());
  carried.node.reset();
  carried.parent.reset();
  carried.parts.clear();
}

void DrawHidden(bool drawn)
{
  for (const auto& handle : carried.hidden) {
    const auto ref = handle.get();
    if (auto* node = ref ? ref->Get3D() : nullptr) node->SetAppCulled(!drawn);
  }
}

void EndCarriedOnGameTask(uint64_t generation)
{
  if (carried.generation > generation) return;
  DetachCarried();
  DrawHidden(true);
  carried = {};
}

bool SafePlacement(RE::PlayerCamera* camera, RE::PlayerCharacter* actor)
{
  auto* ui = RE::UI::GetSingleton();
  const auto* cell = actor ? actor->GetParentCell() : nullptr;
  return camera && actor && ui && cell && cell->IsAttached() && actor->Get3D() && !actor->IsDead() &&
    (camera->IsInFirstPerson() || camera->IsInThirdPerson()) &&
    !ui->IsMenuOpen("Main Menu") && !ui->IsMenuOpen("Loading Menu") && !ui->IsMenuOpen("RaceSex Menu");
}

PreviewResult CarryOnGameTask(const PlacementRequest& request)
{
  if (request.generation != placementGeneration.load()) return {"closed"};
  auto* actor = RE::PlayerCharacter::GetSingleton();
  if (!SafePlacement(RE::PlayerCamera::GetSingleton(), actor)) return {"unavailable"};
  auto* cell = actor->GetParentCell();
  auto* data = cell->GetRuntimeData().loadedData;
  auto* scene = data ? data->cell3D.get() : nullptr;
  if (!scene) return {"unavailable"};
  if (carried.generation != request.generation) {
    EndCarriedOnGameTask(request.generation);
    carried.generation = request.generation;
  }
  // A thing that streams out and back is another reference here, so the page
  // may name others than before.
  if (carried.hiddenIds != request.hidden) {
    DrawHidden(true);
    carried.hidden.clear();
    carried.hiddenIds = request.hidden;
    for (const auto id : request.hidden)
      if (auto* ref = RE::TESForm::LookupByID<RE::TESObjectREFR>(id)) carried.hidden.push_back(ref->GetHandle());
  }
  // Said each time: the game draws a thing anew when it loads it anew.
  DrawHidden(false);

  const auto sight = SightThrough(.5f, .5f);
  if (!sight) return {"no-hit"};
  // Neither people nor what is being carried is aimed at.
  const auto passes = [&](uint32_t target) {
    return target && (std::ranges::find(request.hidden, target) != request.hidden.end() ||
      RE::TESForm::LookupByID<RE::Actor>(target));
  };
  const auto cast = [&](const PlacementAim::Point& a, const PlacementAim::Point& b) -> std::optional<PlacementAim::Hit> {
    RE::NiPoint3 from{a.x, a.y, a.z};
    const RE::NiPoint3 to{b.x, b.y, b.z};
    for (int crossed = 0; crossed < 32; ++crossed) {
      const auto hit = CastRay(*cell, from, to);
      if (!hit) return std::nullopt;
      if (!passes(hit->target))
        return PlacementAim::Hit{{hit->position.x, hit->position.y, hit->position.z},
          {hit->normal.x, hit->normal.y, hit->normal.z}};
      const auto left = to - hit->position;
      const float length = left.Length();
      if (length <= 1.f) return std::nullopt;
      from = hit->position + left/length;
    }
    return std::nullopt;
  };
  const auto head = actor->GetPosition() + RE::NiPoint3(0.f, 0.f, kCarrierHead);
  const auto stand = PlacementAim::Find({sight->from.x, sight->from.y, sight->from.z},
    {sight->direction.x, sight->direction.y, sight->direction.z}, {head.x, head.y, head.z}, request.reach, cast);
  if (!stand || !std::isfinite(stand->x) || !std::isfinite(stand->y) || !std::isfinite(stand->z)) return {"no-hit"};
  const RE::NiPoint3 position{stand->x, stand->y, stand->z};

  bool bounded = false;
  auto* parent = FindPreviewRoom(scene, position, bounded);
  if (!parent && data->portalGraph && bounded) return {"no-hit"};
  if (!parent) parent = scene;
  if (!carried.node || carried.parent.get() != parent || carried.parts != request.parts) {
    DetachCarried();
    RE::NiPointer<RE::NiNode> whole{RE::NiNode::Create(static_cast<uint16_t>(request.parts.size()))};
    if (!whole) return {"model-unavailable"};
    for (const auto& part : request.parts) {
      const auto node = PreviewClone(part.base);
      if (!node) return {"model-unavailable"};
      RE::NiTransform at;
      at.translate = part.offset;
      at.rotate.SetEulerAnglesXYZ(0.f, 0.f, 0.f);
      node->local = at;
      whole->AttachChild(node.get());
    }
    parent->AttachChild(whole.get());
    carried.parent.reset(parent);
    carried.node = whole;
    carried.parts = request.parts;
  }
  RE::NiTransform transform;
  transform.translate = position;
  transform.rotate.SetEulerAnglesXYZ(0.f, 0.f, request.angle * kPi / 180.f);
  carried.node->local = parent->world.Invert() * transform;
  RE::NiUpdateData update{};
  update.flags = RE::NiUpdateData::Flag::kDisableCollision;
  carried.node->Update(update);
  return {"preview", position};
}

// What a preview answered, handed to the page's promise in the next update.
void AnswerPreview(const Napi::Promise::Deferred& deferred, const PreviewResult& result)
{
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


bool SameScene(RE::PlayerCharacter* actor)
{
  return portrait && actor == portrait->actor && actor &&
    actor->GetParentCell() == portrait->cell;
}

// Whether the character's own body can be looked at now. The camera is asked
// for its target only while it is still the game's own.
bool SafePortrait(RE::PlayerCamera* camera, RE::PlayerCharacter* actor)
{
  auto ui = RE::UI::GetSingleton();
  return camera && actor && ui && actor->Get3D() && actor->GetParentCell() &&
    actor->GetParentCell()->IsAttached() &&
    !ui->IsMenuOpen("Main Menu") && !ui->IsMenuOpen("Loading Menu") &&
    !ui->IsMenuOpen("RaceSex Menu") && !actor->IsDead() &&
    !actor->GetOccupiedFurniture() && !actor->IsOnMount() && BrowserApi::HasInputFocus() &&
    ((portrait && portrait->entered) || camera->cameraTarget.get().get() == actor);
}
}

namespace {
// Where a point of the world was drawn in the last frame, in shares of the
// screen, y from the top.
bool DrawnAt(RE::NiCamera* view, const RE::NiPoint3& point, float& x, float& y)
{
  float depth = 0.f;
  RE::NiCamera::WorldPtToScreenPt3(view->GetRuntimeData().worldToCam,
    view->GetRuntimeData2().port, point, x, y, depth, 1.f);
  y = 1.f - y;
  return depth > 0.f && std::isfinite(x) && std::isfinite(y);
}

// Where the last frame drew the character's feet and head.
std::optional<PortraitFrame::Seen> SeenOnScreen(RE::NiCamera* view,
                                                const RE::NiPoint3& feet, float height)
{
  PortraitFrame::Seen seen;
  float headX = 0.f;
  if (!DrawnAt(view, feet, seen.x, seen.feet) ||
      !DrawnAt(view, { feet.x, feet.y, feet.z + height }, headX, seen.head))
    return std::nullopt;
  seen.x = (seen.x + headX) / 2;
  return seen;
}

// The lens the last frame was drawn with, once that frame was drawn by the
// free camera as it was placed: straight ahead of it is then the middle.
std::optional<PortraitFrame::Lens> LensOfLastFrame(RE::NiCamera* view, float yaw)
{
  const auto from = view->world.translate;
  const RE::NiPoint3 ahead(std::sin(yaw) * 100.f, std::cos(yaw) * 100.f, 0.f);
  const RE::NiPoint3 corner(std::cos(yaw) * 50.f, -std::sin(yaw) * 50.f, 50.f);
  float x = 0.f, y = 0.f;
  if (!DrawnAt(view, from + ahead, x, y) || std::abs(x - 0.5f) > 0.005f ||
      std::abs(y - 0.5f) > 0.005f || !DrawnAt(view, from + ahead + corner, x, y))
    return std::nullopt;
  const auto lens = PortraitFrame::LensFrom(x, y);
  return PortraitFrame::IsValid(lens) ? std::optional(lens) : std::nullopt;
}

// Puts the free camera before the character for the next frame. turned: how
// far around them the page has turned it.
void FramePortrait(RE::PlayerCharacter* actor, RE::NiAVObject* body, float turned)
{
  // The game fades and hides the body while its camera is close or in first
  // person, and that can outlive the change to the free camera.
  body->SetAppCulled(false);
  if (auto* fade = body->AsFadeNode()) fade->GetRuntimeData().currentFade = 1.f;
  const auto feet = body->world.translate;
  const float height = actor->GetHeight();
  auto* view = RE::Main::WorldRootCamera();
  if (view) {
    if (const auto lens = LensOfLastFrame(view, portrait->yaw)) portrait->lens = *lens;
    const auto seen = SeenOnScreen(view, feet, height);
    portrait->settled = seen && PortraitFrame::Settled(portrait->hole, *seen, portrait->zoom);
  }
  const auto pose = PortraitFrame::IsValid(portrait->lens)
    ? PortraitFrame::Place(portrait->hole, portrait->lens, height, actor->GetAngleZ(), turned,
                           portrait->zoom)
    : PortraitFrame::Before(actor->GetAngleZ(), turned);
  portrait->free->translation =
    feet + RE::NiPoint3(0.f, 0.f, height / 2) + RE::NiPoint3(pose.x, pose.y, pose.z);
  portrait->free->rotation.x = 0.f;
  portrait->free->rotation.y = pose.yaw;
  portrait->yaw = pose.yaw;
}
}

// Gives the camera back. The lease never wrote the actor's position, facing
// or rotation, the camera's target or the angle of view. restoreMode is false
// when a load or the title takes the scene the old camera belonged to.
void CameraApi::ClearCharacterPortrait(bool restoreMode)
{
  if (!portrait) return;
  const auto saved = std::move(*portrait);
  portrait.reset();
  auto* camera = RE::PlayerCamera::GetSingleton();
  auto* actor = RE::PlayerCharacter::GetSingleton();
  if (!camera) return;
  if (saved.entered) {
    if (camera->cameraStates[RE::CameraStates::kFree].get() == saved.free)
      saved.free->SetInputEventHandlingEnabled(saved.inputEnabled);
    if (camera->IsInFreeCameraMode()) {
      camera->ToggleFreeCameraMode(false);
      if (restoreMode && actor == saved.actor && saved.previous)
        camera->SetState(saved.previous.get());
    }
  }
  // Never replace a furniture, mount, kill or other camera transition.
  if (restoreMode && actor && actor == saved.actor && saved.firstPerson && camera->IsInThirdPerson())
    camera->ForceFirstPerson();
}

Napi::Value CameraApi::SetCharacterPortraitCamera(const Napi::CallbackInfo& info)
{
  auto answer = [&](const char* value) { return Napi::String::New(info.Env(), value); };
  auto refuse = [&] {
    ClearCharacterPortrait();
    return answer("unavailable");
  };
  if (info[0].IsNull()) {
    ClearCharacterPortrait();
    return answer("closed");
  }
  if (loadedObservationActive()) return answer("unavailable");
  // Half a turn is the character's face, as it was with the third person camera.
  const auto angle = NapiHelper::ExtractDouble(info[0], "angle");
  if (!std::isfinite(angle) || std::abs(angle) > 2.0 * kPi) return refuse();
  auto hole = PortraitFrame::kLeftHalf;
  if (info.Length() > 1 && !info[1].IsUndefined()) {
    hole = PortraitFrame::Hole{
      static_cast<float>(NapiHelper::ExtractDouble(info[1], "x")),
      static_cast<float>(NapiHelper::ExtractDouble(info[2], "y")),
      static_cast<float>(NapiHelper::ExtractDouble(info[3], "width")),
      static_cast<float>(NapiHelper::ExtractDouble(info[4], "height")) };
    if (!PortraitFrame::IsValid(hole)) return refuse();
  }
  const float zoom = info.Length() > 5 && !info[5].IsUndefined()
    ? static_cast<float>(NapiHelper::ExtractDouble(info[5], "zoom"))
    : 1.f;
  if (!PortraitFrame::IsZoom(zoom)) return refuse();
  // The interior editor and portrait never own the camera at the same time.
  if (roomCamera) return answer("unavailable");
  // The pinned camera state layout describes SE/AE, not VR.
  if (REL::Module::IsVR()) return answer("unavailable");
  auto* camera = RE::PlayerCamera::GetSingleton();
  auto* actor = RE::PlayerCharacter::GetSingleton();
  if (!SafePortrait(camera, actor)) return refuse();
  auto* free = static_cast<RE::FreeCameraState*>(camera->cameraStates[RE::CameraStates::kFree].get());
  if (!free || (portrait && (!SameScene(actor) || portrait->free != free))) return refuse();
  const auto now = Clock::now();
  if (!portrait) {
    if (!camera->IsInFirstPerson() && !camera->IsInThirdPerson()) return answer("unavailable");
    portrait = PortraitSnapshot{ actor, actor->GetParentCell(), free, camera->IsInFirstPerson(), now };
    if (portrait->firstPerson && !camera->ForceThirdPerson()) return refuse();
  }
  // Another part of the game took the camera, or it never came to stand right.
  if (portrait->entered ? !camera->IsInFreeCameraMode() : camera->IsInFreeCameraMode()) return refuse();
  if (!portrait->live && now - portrait->began >= std::chrono::seconds(2)) return refuse();
  portrait->refreshed = now;
  auto* body = actor->Get3D(false);
  if (!portrait->entered) {
    // The game finishes the way to third person, and shows that body, first.
    if (!camera->IsInThirdPerson() || !body) return answer("pending");
    portrait->previous = camera->currentState;
    portrait->inputEnabled = free->IsInputEventHandlingEnabled();
    portrait->entered = true;
    camera->ToggleFreeCameraMode(false); // Time goes on, the world is shared.
    if (!camera->IsInFreeCameraMode()) return refuse();
    // The camera stays where it is placed: no mouse, key or stick moves it.
    free->SetInputEventHandlingEnabled(false);
  }
  if (!body) return refuse();
  portrait->hole = hole;
  portrait->zoom = zoom;
  FramePortrait(actor, body, static_cast<float>(angle) - kPi);
  if (portrait->settled) portrait->live = true;
  return answer(portrait->live ? "live" : "pending");
}

// Thornswood #9329: keeps the picture in the hole on this machine, as
// Data/Platform/thornswood-portrait-<profile>.jpg, for when the game cannot
// show the character. Only once they stand in the hole; the frame after this
// call writes it, before the page is drawn over it (DX11RenderHandler).
Napi::Value CameraApi::SaveCharacterPortrait(const Napi::CallbackInfo& info)
{
  const auto profile = NapiHelper::ExtractUInt32(info[0], "profile");
  const bool ready = portrait && portrait->live && portrait->settled && portrait->zoom == 1.f;
  if (ready) {
    const auto& hole = portrait->hole;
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
      AnswerPreview(deferred, result);
      previewPending.store(false);
    });
    return deferred.Promise();
  } catch (...) { previewPending.store(false); throw; }
}

// How long a placement outlives the page's last word about it.
void CameraApi::CheckPlacement()
{
  if (placement && (Clock::now() - placement->refreshed > std::chrono::seconds(2) ||
      placement->actor != RE::PlayerCharacter::GetSingleton())) ClearPlacement();
}

void CameraApi::ClearPlacement()
{
  if (!placement) return;
  placement.reset();
  const auto generation = placementGeneration.fetch_add(1);
  if (auto* tasks = SKSE::GetTaskInterface())
    tasks->AddTask([generation]() { EndCarriedOnGameTask(generation); });
}

Napi::Value CameraApi::UpdatePlacement(const Napi::CallbackInfo& info)
{
  if (!g_nativeCallRequirements.vm) throw std::runtime_error("A placement requires the update context");
  const auto session = NapiHelper::ExtractString(info[0], "sessionId");
  const auto parts = NapiHelper::ExtractArray(info[1], "parts");
  const auto angle = NapiHelper::ExtractDouble(info[2], "angle");
  const auto reach = NapiHelper::ExtractDouble(info[3], "reach");
  const auto hidden = NapiHelper::ExtractArray(info[4], "hidden");
  if (session.empty() || session.size() > 64 || !parts.Length() || parts.Length() > kPlacementParts ||
      hidden.Length() > kPlacementParts || !std::isfinite(angle) || std::abs(angle) > 360.f ||
      !std::isfinite(reach) || reach <= 0 || reach > kPlacementReach)
    throw std::runtime_error("Invalid placement");
  if (portrait || roomCamera || loadedObservationActive() || (placement && placement->session != session))
    throw std::runtime_error("The camera is in use");
  PlacementRequest request{0, {}, {}, static_cast<float>(angle), static_cast<float>(reach)};
  for (uint32_t i = 0; i < parts.Length(); ++i) {
    const auto part = NapiHelper::ExtractObject(parts.Get(i), "part");
    const auto offset = NapiHelper::ExtractNiPoint3(part.Get("offset"), "offset");
    if (!std::isfinite(offset[0]) || !std::isfinite(offset[1]) || !std::isfinite(offset[2]))
      throw std::runtime_error("Invalid placement");
    request.parts.push_back({NapiHelper::ExtractUInt32(part.Get("baseId"), "baseId"), {offset[0], offset[1], offset[2]}});
  }
  for (uint32_t i = 0; i < hidden.Length(); ++i)
    request.hidden.push_back(NapiHelper::ExtractUInt32(hidden.Get(i), "hidden"));

  auto* tasks = SKSE::GetTaskInterface();
  if (!tasks || placementPending.exchange(true)) throw std::runtime_error("The placement task is busy");
  try {
    if (!placement) {
      placementGeneration.fetch_add(1);
      placement = Placement{session, RE::PlayerCharacter::GetSingleton(), Clock::now()};
    }
    placement->refreshed = Clock::now();
    request.generation = placementGeneration.load();
    const auto deferred = Napi::Promise::Deferred::New(info.Env());
    tasks->AddTask([deferred, request]() {
      PreviewResult result{"unavailable"};
      try {
        result = CarryOnGameTask(request);
      } catch (const std::exception& error) {
        spdlog::warn("Placement: {}", error.what());
        EndCarriedOnGameTask(request.generation);
      }
      AnswerPreview(deferred, result);
      placementPending.store(false);
    });
    return deferred.Promise();
  } catch (...) { placementPending.store(false); throw; }
}

Napi::Value CameraApi::EndPlacement(const Napi::CallbackInfo& info)
{
  const auto session = NapiHelper::ExtractString(info[0], "sessionId");
  if (placement && placement->session == session) ClearPlacement();
  return info.Env().Undefined();
}
