#pragma once
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <optional>

#include "libespm/MGEF.h"

class MpActor;

// THORNSWOOD (Thornswood #10534). What a spell makes an actor do, or keeps it
// from doing: Calm, Fear, Fury, Turn Undead, Courage and Paralyze. The server
// moves the enemies and works out every blow, so these are its to hold.
// Until this it asked whether such a spell may land and then did nothing.
//
// An actor is in one mood at most, and a later one takes an earlier one's
// place. Being frozen and being rallied are each beside that.
namespace SpellHolds {

enum class Kind : uint8_t
{
  Frozen, // can't move, strike, cast or block
  Calm,   // won't fight, until somebody strikes it
  Fear,   // runs; Turn Undead's too
  Frenzy, // fights whoever is nearest
  Rally   // won't run: ends a fear, and none lands while it lasts
};
constexpr size_t kKinds = 5;

struct Hold
{
  Kind kind = Kind::Frozen;
  uint32_t causerId = 0;
  std::chrono::system_clock::time_point until{};
  uint64_t id = 0;
};

const char* NameOf(Kind kind);

// None for an effect that holds nobody.
std::optional<Kind> KindOf(const espm::MGEF::DATA& effect);

// The spell, enchantment or blow named by sourceId holds the target for this
// long. Asked of the gamemode first (onSpellHold), which knows a boss from a
// wolf and may shorten it to nothing. Whether the target is held.
bool Land(MpActor& causer, MpActor& target, Kind kind, float seconds,
          uint32_t sourceId);

}
