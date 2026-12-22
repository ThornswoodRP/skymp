#include "EffectBanishEvent.h"

#include <fmt/format.h>

EffectBanishEvent::EffectBanishEvent(uint32_t targetId_, uint32_t casterId_,
                                     uint32_t effectId_)
  : targetId(targetId_)
  , casterId(casterId_)
  , effectId(effectId_)
{
}

const char* EffectBanishEvent::GetName() const
{
  return "onEffectBanish";
}

std::string EffectBanishEvent::GetArgumentsJsonArray() const
{
  return fmt::format("[{},{},{}]", targetId, casterId, effectId);
}

void EffectBanishEvent::OnFireSuccess(WorldState*)
{
  // Nothing: the summon is the gamemode's to send back.
}
