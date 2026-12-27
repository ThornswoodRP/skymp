#include "GameplayMenuPolicy.h"
#include "InventoryShortcut.h"
#include <cstdio>
#include <string_view>

namespace {
namespace P = GameplayMenuPolicy;

bool MenusAfterEntry(bool returning)
{
  P::World world;
  world.Request(true);
  world.Title();
  if (world.Eligible(false, true))
    return false;
  if (returning) {
    world.Loading();
    if (world.Eligible(false, false))
      return false;
    world.Loaded(P::PostLoadSucceeded(reinterpret_cast<void*>(std::uintptr_t{1})));
  } else {
    world.Loaded(true); // The SKSE NewGame notification.
  }
  if (world.Eligible(false, false))
    return false;
  const bool live = world.Eligible(true, false);
  if (!live || P::Unpauses(live, "RaceSex Menu")) return false;

  // Run the real Show policy before counting the native pause bit, in the
  // same order as the engine hook. This does not execute Skyrim's update loop.
  const auto show = [live](std::string_view name) {
    constexpr std::uint32_t cursor = 1u << 2;
    std::uint32_t flags = cursor;
    int calls = 0;
    const auto result = P::Show(P::Unpauses(live, name), [&] {
      ++calls;
      flags |= P::Pauses | P::FrozenBackground;
      return 37;
    }, [&] { return flags; }, [&](auto value) { flags = value; });
    return result == 37 && calls == 1 && flags == cursor;
  };
  if (!show("InventoryMenu"))
    return false;
  const auto menu = InventoryShortcut::NewLifetime(0, true);
  if (InventoryShortcut::Request(menu, 0, 23, 23)) return false;
  const auto press = InventoryShortcut::Request(menu, menu, 23, 23);
  if (!InventoryShortcut::Current(press, menu)) return false;
  const auto closed = InventoryShortcut::NewLifetime(menu, false);
  if (InventoryShortcut::Current(press, closed)) return false;
  // Opening a container uses the same Show policy but is not an inventory
  // lifetime: the bound key must not queue a close for the old inventory.
  if (!show("ContainerMenu") ||
      InventoryShortcut::Request(closed, menu, 23, 23) != 0)
    return false;

  // An inventory reopened after storage must ignore the previous close.
  const auto next = InventoryShortcut::NewLifetime(closed, true);
  return show("InventoryMenu") && !InventoryShortcut::Current(press, next) &&
    InventoryShortcut::Request(next, next, 38, 38) == next;
}
}

int main()
{
  using namespace InventoryShortcut;
  if (!Matches(true, true, 23, 23) || !Matches(true, true, 38, 38))
    return 1;
  if (Matches(false, true, 23, 23) || Matches(true, false, 23, 23) ||
      Matches(true, true, 23, 38) || Matches(true, true, 0, 0) ||
      Matches(true, true, 255, 255) || Matches(true, true, 256, 256))
    return 2;
  constexpr auto opened = NewLifetime(0, true);
  constexpr auto shut = NewLifetime(opened, false);
  constexpr auto reopened = NewLifetime(shut, true);
  if (!Current(opened, opened) || Current(0, 0) ||
      Current(opened, shut) || Current(opened, reopened) ||
      Current(shut, shut))
    return 3;
  if (Request(opened, 0, 23, 23) != 0 ||
      Request(opened, opened, 23, 23) != opened ||
      Request(reopened, opened, 23, 23) != 0 ||
      Request(reopened, reopened, 23, 38) != 0)
    return 4;
  const bool returning = MenusAfterEntry(true);
  const bool fresh = MenusAfterEntry(false);
  std::printf("Returning character: %s\nNew character: %s\n",
              returning ? "pass" : "fail", fresh ? "pass" : "fail");
  return returning && fresh ? 0 : 5;
}
