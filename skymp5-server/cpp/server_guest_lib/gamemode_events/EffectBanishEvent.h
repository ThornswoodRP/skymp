#pragma once
#include "GameModeEvent.h"
#include <cstdint>

// THORNSWOOD (Thornswood #9919). A Banish effect (Banish, Expel) landed on a
// creature somebody summoned: its conditions and its level let it. What a
// summon is and how it goes home is the gamemode's (summons.ts), so the
// gamemode sends it back when it hears this. Nothing is refused: the event
// says what happened.
class EffectBanishEvent : public GameModeEvent
{
public:
  EffectBanishEvent(uint32_t targetId_, uint32_t casterId_,
                    uint32_t effectId_);

  const char* GetName() const override;

  // [targetId, casterId, effectId]
  std::string GetArgumentsJsonArray() const override;

private:
  void OnFireSuccess(WorldState* worldState) override;

  uint32_t targetId = 0;
  uint32_t casterId = 0;
  uint32_t effectId = 0;
};
