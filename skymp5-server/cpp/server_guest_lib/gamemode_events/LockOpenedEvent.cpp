#include "LockOpenedEvent.h"

#include <spdlog/spdlog.h>

LockOpenedEvent::LockOpenedEvent(uint32_t refrId_, uint32_t actorId_, How how_)
  : refrId(refrId_)
  , actorId(actorId_)
  , how(how_)
{
}

const char* LockOpenedEvent::GetName() const
{
  return "onLockOpened";
}

std::string LockOpenedEvent::GetArgumentsJsonArray() const
{
  std::string result;
  result += "[";
  result += std::to_string(refrId);
  result += ",";
  result += std::to_string(actorId);
  result += ",";
  result += how == How::kKey ? "\"key\""
    : how == How::kSpell     ? "\"spell\""
                             : "\"lockpick\"";
  result += "]";
  return result;
}

void LockOpenedEvent::OnFireBlocked(WorldState*)
{
  spdlog::warn("LockOpenedEvent::OnFireBlocked - onLockOpened answered "
               "false for {:#x} opening {:#x}, but the lock is already open",
               actorId, refrId);
}

void LockOpenedEvent::OnFireSuccess(WorldState*)
{
  // Nothing: the lock was opened before the event was raised.
}
