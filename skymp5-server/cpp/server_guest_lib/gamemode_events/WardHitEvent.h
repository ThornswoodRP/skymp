#pragma once
#include "GameModeEvent.h"
#include <cstdint>

// THORNSWOOD (Thornswood #10535). A spell came at somebody who holds a ward.
// With nothing left of the ward it broke, and what it could not stop has
// landed. Nothing is refused: the event says what happened.
class WardHitEvent : public GameModeEvent
{
public:
  WardHitEvent(uint32_t holderId_, uint32_t casterId_, uint32_t spellId_,
               float stopped_, float left_);

  const char* GetName() const override;

  // [holderId, casterId, spellId, how much was stopped, how much is left]
  std::string GetArgumentsJsonArray() const override;

private:
  void OnFireSuccess(WorldState* worldState) override;

  uint32_t holderId = 0;
  uint32_t casterId = 0;
  uint32_t spellId = 0;
  float stopped = 0.f;
  float left = 0.f;
};
