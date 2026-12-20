#include "DungeonGeometryApi.h"
#include "CallNativeApi.h"
#include "SkyrimPlatform.h"
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <mutex>
#include <optional>
#include <vector>

extern CallNativeApi::NativeCallRequirements g_nativeCallRequirements;
namespace {
using Point = std::array<float, 3>;
struct Hit { float z, normalZ; };
std::optional<Hit> Ray(const RE::hkpWorld& world, const Point& from, const Point& to) {
  const auto scale = RE::bhkWorld::GetWorldScale();
  RE::hkpWorldRayCastInput input{};
  RE::hkpWorldRayCastOutput output{};
  input.from = RE::hkVector4(from[0]*scale, from[1]*scale, from[2]*scale, 0.f);
  input.to = RE::hkVector4(to[0]*scale, to[1]*scale, to[2]*scale, 0.f);
  input.filterInfo = static_cast<uint32_t>(RE::COL_LAYER::kLOS);
  input.enableShapeCollectionFilter = true;
  output.Reset();
  // The caller holds bhkWorld::worldLock and checks the underlying Havok world.
  // Avoid the Bethesda picking wrapper implicated by crash +0E865FE.
  world.CastRay(input, output);
  if (!output.HasHit() || !std::isfinite(output.hitFraction)) return std::nullopt;
  const auto fraction = output.hitFraction;
  if (fraction < 0.f || fraction > 1.f) return std::nullopt;
  return Hit{from[2] + fraction*(to[2]-from[2]), output.normal.Dot3(RE::hkVector4(0.f,0.f,1.f,0.f))};
}
struct Result { bool valid; const char* reason; float ground; };
Result CheckPoint(const RE::hkpWorld& world, Point pos, float radius, float height) {
  const auto floor = Ray(world, {pos[0],pos[1],pos[2]+64}, {pos[0],pos[1],pos[2]-96});
  if (!floor || !std::isfinite(floor->normalZ) || std::abs(floor->z-pos[2])>64 || floor->normalZ<.65f) return {false,"no_stable_ground",0};
  pos[2] = floor->z;
  constexpr std::array<std::array<float,2>,5> supports{{{0,0},{1,0},{-1,0},{0,1},{0,-1}}};
  for (const auto& offset : supports) {
    const float x=pos[0]+offset[0]*radius*.8f, y=pos[1]+offset[1]*radius*.8f;
    const auto support=Ray(world,{x,y,pos[2]+48},{x,y,pos[2]-64});
    if (!support || !std::isfinite(support->normalZ) || support->normalZ<.65f || std::abs(support->z-pos[2])>32) return {false,"insufficient_ground_support",0};
    if (Ray(world,{x,y,pos[2]+8},{x,y,pos[2]+height+12})) return {false,"insufficient_headroom",0};
  }
  constexpr std::array<std::array<float,2>,8> ring{{{1,0},{.7071f,.7071f},{0,1},{-.7071f,.7071f},{-1,0},{-.7071f,-.7071f},{0,-1},{.7071f,-.7071f}}};
  for (const auto z : {pos[2]+16, pos[2]+height*.5f, pos[2]+height-4}) for (const auto& offset : ring) {
    if (Ray(world,{pos[0],pos[1],z},{pos[0]+offset[0]*radius,pos[1]+offset[1]*radius,z})) return {false,"blocked_body_space",0};
  }
  return {true,"checked",pos[2]};
}

struct Probe { Point pos; float radius, height; };
struct ProbeResult { const char* status; const char* reason; std::optional<float> ground; };
std::atomic<bool> g_requestPending{false};

// Called only by the SKSE game-task callback below, never by the JS entry point.
// Do not infer task provenance from RE::Main::threadID: that comparison rejected
// the queued task on the reported 1.6.1170 runtime before any point was checked.
std::vector<ProbeResult> CheckOnGameTask(uint32_t id, const std::vector<Probe>& points, uint32_t callerThread) {
  std::vector<ProbeResult> results;
  results.reserve(points.size());
  const auto executionThread=GetCurrentThreadId();
  if(callerThread==executionThread)
    throw std::runtime_error("Dungeon geometry SKSE task is still on the JavaScript worker");
  static std::once_flag loggedThread;
  std::call_once(loggedThread,[&] {
    spdlog::info("DungeonGeometry v4: SKSE game task; callerThread={}, executionThread={}",callerThread,executionThread);
  });
  auto* player=RE::PlayerCharacter::GetSingleton();
  auto* cell=player?player->GetParentCell():nullptr;
  auto* ui=RE::UI::GetSingleton();
  const bool ready=ui&&!ui->IsMenuOpen("Loading Menu")&&!ui->IsMenuOpen("Main Menu")&&player&&player->Get3D();
  // Retain the wrapper throughout the lock and all ray samples.
  RE::NiPointer<RE::bhkWorld> world{ready&&cell&&cell->IsAttached()?cell->GetbhkWorld():nullptr};
  const auto location=player?(player->GetWorldspace()?player->GetWorldspace()->GetFormID():cell?cell->GetFormID():0):0;
  for(const auto& point:points) {
    const auto& pos=point.pos;
    const auto p=player?player->GetPosition():RE::NiPoint3{};
    const float distance=(pos[0]-p.x)*(pos[0]-p.x)+(pos[1]-p.y)*(pos[1]-p.y)+(pos[2]-p.z)*(pos[2]-p.z);
    if(!world||location!=id||distance>4096.f*4096.f) {
      results.push_back({"unloaded","cell_not_loaded",std::nullopt});
    } else {
      RE::BSReadLockGuard guard(world->worldLock);
      const auto* havok=world->GetWorld1();
      if(!cell->IsAttached()||cell!=player->GetParentCell()||!havok||!havok->broadPhase||!havok->collisionFilter||!havok->collisionDispatcher) {
        results.push_back({"unloaded","physics_not_ready",std::nullopt});
      } else {
        const auto checked=CheckPoint(*havok,pos,point.radius,point.height);
        results.push_back({checked.valid?"valid":"blocked",checked.reason,
          checked.valid?std::optional<float>{checked.ground}:std::nullopt});
      }
    }
  }
  return results;
}
}

Napi::Value DungeonGeometryApi::Check(const Napi::CallbackInfo& info) {
  if (!g_nativeCallRequirements.vm) throw std::runtime_error("Dungeon geometry requests require the update context");
  const auto id=NapiHelper::ExtractUInt32(info[0],"cellId");
  const auto values=NapiHelper::ExtractArray(info[1],"points");
  if (!values.Length()||values.Length()>6) throw std::runtime_error("Dungeon geometry batch must contain one to six positions");
  std::vector<Probe> points;
  points.reserve(values.Length());
  // Parse JS values on the JS thread. Do not read any game objects here.
  for(uint32_t i=0;i<values.Length();++i) {
    const auto point=NapiHelper::ExtractObject(values.Get(i),"point");
    const auto array=NapiHelper::ExtractArray(point.Get("pos"),"pos");
    if(array.Length()!=3)throw std::runtime_error("Dungeon position needs three coordinates");
    Point pos{};
    for(uint32_t k=0;k<3;++k) {
      const auto n=NapiHelper::ExtractDouble(array.Get(k),"coordinate");
      if(!std::isfinite(n)||std::abs(n)>10000000)throw std::runtime_error("Invalid dungeon coordinate");
      pos[k]=static_cast<float>(n);
    }
    const auto radius=NapiHelper::ExtractDouble(point.Get("radius"),"radius");
    const auto height=NapiHelper::ExtractDouble(point.Get("height"),"height");
    if(!std::isfinite(radius)||radius<8||radius>512||!std::isfinite(height)||height<32||height>1024)
      throw std::runtime_error("Invalid dungeon creature bounds");
    points.push_back({pos,static_cast<float>(radius),static_cast<float>(height)});
  }
  const auto* tasks=SKSE::GetTaskInterface();
  if(!tasks)throw std::runtime_error("SKSE game-task interface is unavailable");
  if(g_requestPending.exchange(true))throw std::runtime_error("A dungeon geometry request is already queued");
  const auto requestedAt=std::chrono::steady_clock::now();
  const auto callerThread=GetCurrentThreadId();
  try {
    const auto deferred=Napi::Promise::Deferred::New(info.Env());
    tasks->AddTask([id,points=std::move(points),deferred,requestedAt,callerThread]() {
      std::vector<ProbeResult> results;
      std::string error;
      try {
        if(std::chrono::steady_clock::now()-requestedAt>std::chrono::seconds(5))
          results.assign(points.size(),{"unloaded","geometry_request_expired",std::nullopt});
        else results=CheckOnGameTask(id,points,callerThread);
      } catch(const std::exception& e) {error=e.what();}
      // No Napi calls or JS objects on the game thread. Finish on the next JS update.
      SkyrimPlatform::GetSingleton()->AddUpdateTask([deferred,results=std::move(results),error=std::move(error)](Napi::Env env) {
        if(static_cast<napi_env>(env)!=static_cast<napi_env>(deferred.Env()))return;
        if(!error.empty()) {deferred.Reject(Napi::Error::New(env,error).Value());return;}
        auto array=Napi::Array::New(env,results.size());
        for(uint32_t i=0;i<results.size();++i) {
          auto result=Napi::Object::New(env);
          result.Set("status",results[i].status);result.Set("reason",results[i].reason);
          if(results[i].ground)result.Set("groundZ",*results[i].ground);
          array.Set(i,result);
        }
        deferred.Resolve(array);
      });
      g_requestPending.store(false);
    });
    return deferred.Promise();
  } catch(...) {g_requestPending.store(false);throw;}
}
