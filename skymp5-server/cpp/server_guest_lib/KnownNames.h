#pragma once
#include <cstdint>
#include <unordered_map>
#include <unordered_set>
#include <vector>

class MpActor;
class MpObjectReference;
class WorldState;
struct Appearance;

// THORNSWOOD (Thornswood #7476). Whose name each person's game is told.
//
// The name over a head, the one the crosshair and the console read, and the
// one every appearance message carries are all appearance.name, and upstream
// sends that to every game that streams the actor in. Patrick, 29 Nov 2026:
// a name shows as Stranger until the two people are friends. That has to be
// decided here, per listener, because once a game has been sent the real name
// it has it: a plugin that drew Stranger over the top would only be hiding a
// name the game already holds.
//
// The gamemode owns who knows whom (its friends lists) and writes it here as a
// whole set per listener. Every message that carries another person's
// appearance asks Apply for that listener's copy.
class KnownNames
{
public:
  static constexpr const char* kStranger = "Stranger";

  // On: a person's name reaches only the games of people who know them, and
  // everybody else is told Stranger. Off (upstream): every game is told
  // every name. The gamemode turns it on as it loads, before anybody joins.
  void SetOnlyKnown(bool on) noexcept;
  bool IsOnlyKnown() const noexcept;

  // Replaces the set of actors whose names the listener's game is told. For
  // every person already streamed into that game whose name it now has to be
  // told differently, the game is sent their appearance with the name it may
  // see, so the name over their head changes where they stand.
  void SetKnown(WorldState& worldState, uint32_t listenerFormId,
                const std::vector<uint32_t>& knownFormIds);

  // Whether the listener's game is told the emitter's real name.
  bool Knows(const MpActor& emitter, const MpObjectReference& listener) const;

  // Writes into `appearance` (a copy of the emitter's) the name the
  // listener's game is told.
  void Apply(const MpActor& emitter, const MpObjectReference& listener,
             Appearance& appearance) const;

private:
  bool onlyKnown = false;
  std::unordered_map<uint32_t, std::unordered_set<uint32_t>> known;
};
