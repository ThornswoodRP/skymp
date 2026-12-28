#include "SpellHealedEvent.h"

#include <fmt/format.h>

SpellHealedEvent::SpellHealedEvent(uint32_t targetId_, uint32_t casterId_,
                                   uint32_t spellId_, float amount_)
  : targetId(targetId_)
  , casterId(casterId_)
  , spellId(spellId_)
  , amount(amount_)
{
}

const char* SpellHealedEvent::GetName() const
{
  return "onSpellHealed";
}

std::string SpellHealedEvent::GetArgumentsJsonArray() const
{
  return fmt::format("[{},{},{},{}]", targetId, casterId, spellId, amount);
}

void SpellHealedEvent::OnFireSuccess(WorldState*)
{
  // Nothing: the health is already given.
}
