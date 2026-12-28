#include "WeaponPoisonedEvent.h"

#include <fmt/format.h>

WeaponPoisonedEvent::WeaponPoisonedEvent(uint32_t personId_,
                                         uint32_t poisonId_,
                                         uint32_t weaponId_)
  : personId(personId_)
  , poisonId(poisonId_)
  , weaponId(weaponId_)
{
}

const char* WeaponPoisonedEvent::GetName() const
{
  return "onWeaponPoisoned";
}

std::string WeaponPoisonedEvent::GetArgumentsJsonArray() const
{
  return fmt::format("[{},{},{}]", personId, poisonId, weaponId);
}

void WeaponPoisonedEvent::OnFireSuccess(WorldState*)
{
  // Nothing: the poison is already on the blade.
}
