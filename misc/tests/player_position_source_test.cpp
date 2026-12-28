// Thornswood #8752. The door replay depends on the positionPlayer sink
// receiving the same transitions as the native move trace.
#include <concepts>
#include <cstdio>
#include <type_traits>

namespace RE {
template <class E>
struct BSTEventSource
{};

struct ScriptEventSourceHolder
{
  static ScriptEventSourceHolder* GetSingleton();
  template <class E>
  BSTEventSource<E>* GetEventSource();
};

struct PositionPlayerEvent
{};

struct MenuOpenCloseEvent
{};

struct UI : BSTEventSource<MenuOpenCloseEvent>
{
  static UI* GetSingleton()
  {
    static UI ui;
    return &ui;
  }
};

// CommonLibSSE exposes the player source as a base on SE only. With AE
// support enabled it locates the source through an accessor at runtime.
struct PlayerCharacter
#ifndef ENABLE_SKYRIM_AE
  : BSTEventSource<PositionPlayerEvent>
#endif
{
  inline static PlayerCharacter* current = nullptr;
  static PlayerCharacter* GetSingleton() { return current; }

#ifdef ENABLE_SKYRIM_AE
  BSTEventSource<PositionPlayerEvent> positions;
  auto* AsPositionPlayerEventSource() { return &positions; }
#else
  BSTEventSource<PositionPlayerEvent>* AsPositionPlayerEventSource()
  {
    return this;
  }
#endif
};
}

#include "Concepts.h"
#include "EventUtils.h"

int main()
{
  using Player = RE::PlayerCharacter;
  const auto source = [] {
    return GetEventSource<Player, RE::PositionPlayerEvent>();
  };

  if (source()) {
    std::puts("FAIL: registered a position source before the player existed");
    return 1;
  }
  Player player;
  Player::current = &player;
  if (source() != player.AsPositionPlayerEventSource()) {
    std::puts("FAIL: positionPlayer does not use the player's event source");
    return 1;
  }
  if (GetEventSource<RE::UI, RE::MenuOpenCloseEvent>() !=
      RE::UI::GetSingleton()) {
    std::puts("FAIL: menu events lost their own singleton source");
    return 1;
  }
  Player::current = nullptr;
  if (source()) {
    std::puts("FAIL: retained a position source after the player left");
    return 1;
  }
  std::puts("PASS: positionPlayer and the native move trace share a source");
}
