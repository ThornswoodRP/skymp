#pragma once
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

#include "libespm/MGEF.h"

class MpActor;

// THORNSWOOD (Thornswood #10534). What a spell makes an actor do, or keeps it
// from doing: Calm, Fear, Fury, Turn Undead, Courage and Paralyze. The server
// moves the enemies and works out every blow, so these are its to hold.
// Until this it asked whether such a spell may land and then did nothing.
// Invisibility (Thornswood #10550) is held here too: who sees somebody is the
// same for everybody near, and what ends it happens on the server.
//
// An actor is in one mood at most (IsMood), and a later one takes an earlier
// one's place. What is no mood stands beside it.
namespace SpellHolds {

enum class Kind : uint8_t
{
  Frozen,    // can't move, strike, cast or block
  Calm,      // won't fight, until somebody strikes it
  Fear,      // runs; Turn Undead's too
  Frenzy,    // fights whoever is nearest
  Rally,     // won't run: ends a fear, and none lands while it lasts
  Invisible, // until they strike, shoot, cast or touch something
  // Thornswood #10588.
  Command, // fights for whoever cast it (Actor.SetPlayerTeammate)
  Blind,   // runs without seeing where
  Rooted   // can't take a step, and may strike and cast
};
constexpr size_t kKinds = 9;

struct Hold
{
  Kind kind = Kind::Frozen;
  uint32_t causerId = 0;
  std::chrono::system_clock::time_point until{};
  uint64_t id = 0;
  // Thornswood #10588. The spell and the magic effect that hold it, or 0.
  uint32_t sourceId = 0;
  uint32_t effectId = 0;
};

const char* NameOf(Kind kind);
bool IsMood(Kind kind);
std::optional<Kind> KindNamed(std::string_view name);

// None for an effect that holds nobody.
std::optional<Kind> KindOf(const espm::MGEF::DATA& effect);

// The spell, enchantment or blow named by sourceId holds the target for this
// long. Asked of the gamemode first (onSpellHold), which knows a boss from a
// wolf and may shorten it to nothing. For how many seconds the target is
// held, 0 when it is not.
float Land(MpActor& causer, MpActor& target, Kind kind, float seconds,
           uint32_t sourceId, uint32_t effectId = 0);

// Whether a spell of this kind with an area reaches the caster's enemies too.
bool IsForEnemiesToo(Kind kind);
}
