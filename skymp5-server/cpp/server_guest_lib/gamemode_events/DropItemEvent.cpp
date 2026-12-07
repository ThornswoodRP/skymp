#include "DropItemEvent.h"

#include "MpActor.h"
#include "WorldState.h"

DropItemEvent::DropItemEvent(uint32_t refrId_, uint32_t baseId_,
                             uint32_t count_)
  : refrId(refrId_)
  , baseId(baseId_)
  , count(count_)
{
}

const char* DropItemEvent::GetName() const
{
  return "onDropItem";
}

std::string DropItemEvent::GetArgumentsJsonArray() const
{
  std::string result;
  result += "[";
  result += std::to_string(refrId);
  result += ",";
  result += std::to_string(baseId);
  result += ",";
  result += std::to_string(count);
  result += "]";
  return result;
}

void DropItemEvent::OnFireSuccess(WorldState*)
{
  // Do nothing. Handled in MpActor
}

// THORNSWOOD PATCH (Thornswood #8300). See PutItemEvent::OnFireBlocked. The
// dropper is refrId, the actor MpActor::DropItem fired this for.
void DropItemEvent::OnFireBlocked(WorldState* worldState)
{
  worldState->GetFormAt<MpActor>(refrId).SendInventoryUpdate();
}
