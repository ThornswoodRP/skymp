#include "WardHitEvent.h"

#include <fmt/format.h>

WardHitEvent::WardHitEvent(uint32_t holderId_, uint32_t casterId_,
                           uint32_t spellId_, float stopped_, float left_)
  : holderId(holderId_)
  , casterId(casterId_)
  , spellId(spellId_)
  , stopped(stopped_)
  , left(left_)
{
}

const char* WardHitEvent::GetName() const
{
  return "onWardHit";
}

std::string WardHitEvent::GetArgumentsJsonArray() const
{
  return fmt::format("[{},{},{},{},{}]", holderId, casterId, spellId, stopped,
                     left);
}

void WardHitEvent::OnFireSuccess(WorldState*)
{
  // Nothing: the ward has already stopped what it could.
}
