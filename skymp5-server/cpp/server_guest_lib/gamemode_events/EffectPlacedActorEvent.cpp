#include "EffectPlacedActorEvent.h"

#include <fmt/format.h>

EffectPlacedActorEvent::EffectPlacedActorEvent(uint32_t actorId_,
                                               uint32_t casterId_,
                                               uint32_t targetId_,
                                               uint32_t effectId_,
                                               float durationSeconds_)
  : actorId(actorId_)
  , casterId(casterId_)
  , targetId(targetId_)
  , effectId(effectId_)
  , durationSeconds(durationSeconds_)
{
}

const char* EffectPlacedActorEvent::GetName() const
{
  return "onEffectPlacedActor";
}

std::string EffectPlacedActorEvent::GetArgumentsJsonArray() const
{
  return fmt::format("[{},{},{},{},{}]", actorId, casterId, targetId,
                     effectId, durationSeconds);
}

void EffectPlacedActorEvent::OnFireSuccess(WorldState*)
{
  // Nothing: the actor was placed before the event was raised.
}
