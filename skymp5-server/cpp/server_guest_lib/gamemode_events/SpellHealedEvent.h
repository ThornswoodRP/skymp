#pragma once
#include "GameModeEvent.h"
#include <cstdint>

// THORNSWOOD (Thornswood #10541). A spell gave health back to somebody other
// than its caster. An area heal says it once for each person it reached, a
// held one once a second. Nobody at full health is among them, nor a risen
// person, whom a heal burns. Nothing is refused: the event says what happened.
class SpellHealedEvent : public GameModeEvent
{
public:
  SpellHealedEvent(uint32_t targetId_, uint32_t casterId_, uint32_t spellId_,
                   float amount_);

  const char* GetName() const override;

  // [targetId, casterId, spellId, health given back]
  std::string GetArgumentsJsonArray() const override;

private:
  void OnFireSuccess(WorldState* worldState) override;

  uint32_t targetId = 0;
  uint32_t casterId = 0;
  uint32_t spellId = 0;
  float amount = 0.f;
};
