#include "PickUpItemEvent.h"

#include <spdlog/spdlog.h>

PickUpItemEvent::PickUpItemEvent(uint32_t refrId_, uint32_t actorId_,
                                 uint32_t baseId_, uint32_t count_,
                                 uint32_t droppedBy_, uint32_t owner_)
  : refrId(refrId_)
  , actorId(actorId_)
  , baseId(baseId_)
  , count(count_)
  , droppedBy(droppedBy_)
  , owner(owner_)
{
}

const char* PickUpItemEvent::GetName() const
{
  return "onPickUpItem";
}

std::string PickUpItemEvent::GetArgumentsJsonArray() const
{
  std::string result;
  result += "[";
  result += std::to_string(refrId);
  result += ",";
  result += std::to_string(actorId);
  result += ",";
  result += std::to_string(baseId);
  result += ",";
  result += std::to_string(count);
  result += ",";
  result += std::to_string(droppedBy);
  result += ",";
  result += std::to_string(owner);
  result += "]";
  return result;
}

void PickUpItemEvent::OnFireBlocked(WorldState*)
{
  spdlog::warn("PickUpItemEvent::OnFireBlocked - onPickUpItem answered "
               "false for {:#x} picking up {:#x}, but the items are already "
               "given; refuse a pickup at onActivate",
               actorId, refrId);
}

void PickUpItemEvent::OnFireSuccess(WorldState*)
{
  // Nothing: the items were given before the event was raised.
}
