#include "ArrowLandedHook.h"
#include "EventsApi.h"
#include "JsUtils.h"

#include <mutex>
#include <vector>

/*
  THORNSWOOD PATCH (Thornswood #8993). ArrowProjectile's virtual 0xBD is
  AddImpact, which the game calls when an arrow strikes something and which
  decides what the arrow does there (MissileProjectile::impactResult): it
  sticks, bounces, impales a body or is destroyed. An arrow that sticks in
  anything but a body lies in the world from then on, and only that one is
  told about. An arrow in a body is left as the game has it.

  The game may call AddImpact off its main thread, from the physics, so the
  hook only notes the landing; SendLandings hands it to the scripts on the
  game's update.
*/
namespace {
struct Landing
{
  uint32_t projectileId = 0;
  RE::ObjectRefHandle shooter;
  uint32_t ammoId = 0;
  uint32_t stuckInId = 0;
  RE::NiPoint3 pos;
  RE::NiPoint3 angle;
};

std::mutex g_mutex;
std::vector<Landing> g_landings;

using AddImpactFn = void(RE::ArrowProjectile*, RE::TESObjectREFR*,
                         const RE::NiPoint3&, const RE::NiPoint3&,
                         RE::hkpCollidable*, std::int32_t, std::uint32_t);
AddImpactFn* _AddImpact = nullptr;

void AddImpact(RE::ArrowProjectile* self, RE::TESObjectREFR* ref,
               const RE::NiPoint3& targetLoc, const RE::NiPoint3& velocity,
               RE::hkpCollidable* collidable, std::int32_t arg6,
               std::uint32_t arg7)
{
  _AddImpact(self, ref, targetLoc, velocity, collidable, arg6, arg7);

  if (!self) {
    return;
  }
  // CommonLibSSE NG keeps these behind accessors, since their offsets moved
  // between game versions.
  const auto result = self->GetMissileRuntimeData().impactResult;
  const auto& runtime = self->GetProjectileRuntimeData();
  const bool inBody = ref && ref->Is(RE::FormType::ActorCharacter);
  logger::info("arrow {:x} of ammo {:x} struck {:x}{} at {:.0f} {:.0f} "
               "{:.0f}: impact result {}",
               self->GetFormID(),
               runtime.ammoSource ? runtime.ammoSource->GetFormID() : 0,
               ref ? ref->GetFormID() : 0, inBody ? " (a body)" : "",
               targetLoc.x, targetLoc.y, targetLoc.z,
               static_cast<int>(result));
  if (result != RE::ImpactResult::kStick || inBody) {
    return;
  }

  // THORNSWOOD PATCH (Thornswood #8569). A spell can fire an arrow-type
  // projectile too: it sticks like an arrow, with no ammo behind it. Such a
  // landing is told with no ammo, so the scripts can take it away like any
  // other, rather than dropped here, which left every one of them stuck on
  // every screen that drew it.
  Landing landing;
  landing.projectileId = self->GetFormID();
  landing.shooter = runtime.shooter;
  landing.ammoId = runtime.ammoSource ? runtime.ammoSource->GetFormID() : 0;
  landing.stuckInId = ref ? ref->GetFormID() : 0;
  landing.pos = targetLoc;
  landing.angle = self->GetAngle();
  std::lock_guard lock(g_mutex);
  g_landings.push_back(landing);
}

float Degrees(float radians)
{
  constexpr float kPi = 3.14159265358979f;
  return radians * 180.f / kPi;
}
}

void ArrowLandedHook::Install()
{
  REL::Relocation<std::uintptr_t> vtbl{ RE::VTABLE_ArrowProjectile[0] };
  _AddImpact =
    reinterpret_cast<AddImpactFn*>(vtbl.write_vfunc(0xBD, AddImpact));
  logger::info("ArrowProjectile hooked so a landed arrow is told to the "
               "scripts (arrowLanded)");
}

void ArrowLandedHook::SendLandings(Napi::Env env)
{
  std::vector<Landing> landings;
  {
    std::lock_guard lock(g_mutex);
    landings.swap(g_landings);
  }
  for (const auto& landing : landings) {
    // No ammo for a spell's arrow (ammoId 0): told with ammo undefined. An
    // ammo id that no longer names an ammo is not a landing anybody can use.
    auto ammo = landing.ammoId
      ? RE::TESForm::LookupByID<RE::TESAmmo>(landing.ammoId)
      : nullptr;
    if (landing.ammoId && !ammo) {
      continue;
    }
    auto projectile =
      RE::TESForm::LookupByID<RE::TESObjectREFR>(landing.projectileId);
    auto stuckIn = landing.stuckInId
      ? RE::TESForm::LookupByID<RE::TESObjectREFR>(landing.stuckInId)
      : nullptr;
    auto shooter = landing.shooter.get();
    auto shooterActor = shooter ? shooter->As<RE::Actor>() : nullptr;

    auto obj = Napi::Object::New(env);
    AddObjProperty(&obj, "projectile", projectile, "ObjectReference");
    AddObjProperty(&obj, "shooter", shooterActor, "Actor");
    AddObjProperty(&obj, "ammo", ammo, "Ammo");
    AddObjProperty(&obj, "stuckIn", stuckIn, "ObjectReference");
    AddObjProperty(&obj, "x", landing.pos.x);
    AddObjProperty(&obj, "y", landing.pos.y);
    AddObjProperty(&obj, "z", landing.pos.z);
    AddObjProperty(&obj, "angleX", Degrees(landing.angle.x));
    AddObjProperty(&obj, "angleY", Degrees(landing.angle.y));
    AddObjProperty(&obj, "angleZ", Degrees(landing.angle.z));
    EventsApi::SendEvent("arrowLanded", { obj });
  }
}
