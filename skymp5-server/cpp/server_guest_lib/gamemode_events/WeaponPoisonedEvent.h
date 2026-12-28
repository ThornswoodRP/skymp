#pragma once
#include "GameModeEvent.h"
#include <cstdint>

// THORNSWOOD (Thornswood #10529). A person put a poison from their pack on the
// weapon in their hand. The bottle is spent and the poison is on the blade.
// Nothing is refused: the event says what happened.
class WeaponPoisonedEvent : public GameModeEvent
{
public:
  WeaponPoisonedEvent(uint32_t personId_, uint32_t poisonId_,
                      uint32_t weaponId_);

  const char* GetName() const override;

  // [personId, the bottle's base id, the weapon's base id]
  std::string GetArgumentsJsonArray() const override;

private:
  void OnFireSuccess(WorldState* worldState) override;

  uint32_t personId = 0;
  uint32_t poisonId = 0;
  uint32_t weaponId = 0;
};
