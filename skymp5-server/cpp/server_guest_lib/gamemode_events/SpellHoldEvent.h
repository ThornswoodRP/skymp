#pragma once
#include "GameModeEvent.h"
#include "SpellHolds.h"
#include <cstdint>

// THORNSWOOD (Thornswood #10534). Asked before a spell freezes, calms,
// frightens, enrages, rallies or hides an actor. A listener changes how long
// it holds with the target's spellHoldSeconds property, readable and writable
// only inside its own onSpellHold: 0 lets the spell do nothing. What it
// returns is not read.
class SpellHoldEvent : public GameModeEvent
{
public:
  SpellHoldEvent(uint32_t targetId_, uint32_t causerId_,
                 SpellHolds::Kind kind_, float seconds_, uint32_t sourceId_);

  const char* GetName() const override;

  // [targetId, causerId, "frozen"|"calm"|"fear"|"frenzy"|"rally"|
  //  "invisible", seconds, the spell, enchantment or weapon]
  std::string GetArgumentsJsonArray() const override;

  uint32_t GetTargetId() const noexcept;
  float GetSeconds() const noexcept;

  // 0 or more. False, and nothing changed, for anything else.
  bool SetSeconds(float seconds_);

private:
  void OnFireSuccess(WorldState*) override {}

  uint32_t targetId = 0;
  uint32_t causerId = 0;
  SpellHolds::Kind kind = SpellHolds::Kind::Frozen;
  float seconds = 0.f;
  uint32_t sourceId = 0;
};
