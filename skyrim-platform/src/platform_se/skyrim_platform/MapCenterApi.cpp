#include "MapCenterApi.h"
#include <RE/M/MapMenu.h>
#include <RE/M/MapCamera.h>
#include <cstdint>
#include <cmath>

Napi::Value MapCenterApi::Center(const Napi::CallbackInfo& info)
{
  auto result = [&](const char* status) { return Napi::String::New(info.Env(), status); };
  const auto worldId = NapiHelper::ExtractDouble(info[0], "worldId");
  const auto x = NapiHelper::ExtractDouble(info[1], "x");
  const auto y = NapiHelper::ExtractDouble(info[2], "y");
  if (!std::isfinite(worldId) || worldId<=0 || worldId>=0xff000000u || std::floor(worldId)!=worldId ||
      !std::isfinite(x) || !std::isfinite(y) || std::abs(x)>1e7 || std::abs(y)>1e7 || REL::Module::IsVR())
    return result("unavailable");
  auto* world = RE::TESForm::LookupByID<RE::TESWorldSpace>(static_cast<uint32_t>(worldId));
  auto* ui = RE::UI::GetSingleton();
  if (!world || !ui) return result("unavailable");
  if (!ui->IsMenuOpen(RE::MapMenu::MENU_NAME)) return result("pending");
  const auto menu = ui->GetMenu<RE::MapMenu>();
  if (!menu) return result("pending");
  auto& data = menu->GetRuntimeData2();
  // MapMenu owns map data and its worldspace render context. Changing these
  // pointers does not rebuild that context. It is safe to pan only the map
  // that really is open for the requested worldspace.
  if (data.worldSpace!=world || data.camera.worldSpace!=world)
    return result("other-world");
  auto* state = data.camera.currentState.get();
  if (!state) return result("pending");
  static REL::Relocation<std::uintptr_t> vtable{ RE::MapCameraStates::World::VTABLE[0] };
  if (*reinterpret_cast<std::uintptr_t*>(state)!=vtable.address()) return result("pending");
  auto* map = static_cast<RE::MapCameraStates::World*>(state);
  const auto* bounds=map->mapData;
  if (!bounds) return result("pending");
  const auto& lo=bounds->minimumCoordinates;
  const auto& hi=bounds->maximumCoordinates;
  if (!std::isfinite(lo.x)||!std::isfinite(lo.y)||!std::isfinite(hi.x)||!std::isfinite(hi.y)||lo.x>=hi.x||lo.y>=hi.y)
    return result("unavailable");
  if (x<lo.x||x>hi.x||y<lo.y||y>hi.y) return result("unavailable");
  map->currentPosition.x=static_cast<float>(x);
  map->currentPosition.y=static_cast<float>(y);
  map->currentPositionScrollOffset.x=0.0f;
  map->currentPositionScrollOffset.y=0.0f;
  return result("centered");
}
