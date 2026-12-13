#include "TakeItemEvent.h"

#include "CustomEvent.h"
#include "MpActor.h"
#include "MpObjectReference.h"
#include <nlohmann/json.hpp>

TakeItemEvent::TakeItemEvent(MpActor* actor_, MpObjectReference* sourceRefr_,
                             const Inventory::Entry& entry_)
  : actor(actor_)
  , sourceRefr(sourceRefr_)
  , entry(entry_)
{
}

const char* TakeItemEvent::GetName() const
{
  return "onTakeItem";
}

std::string TakeItemEvent::GetArgumentsJsonArray() const
{
  std::string result;
  result += "[";
  result += std::to_string(sourceRefr->GetFormId());
  result += ",";
  result += std::to_string(actor->GetFormId());
  result += ",";
  result += std::to_string(entry.baseId);
  result += ",";
  result += std::to_string(entry.count); // TODO: implement extra data
  result += "]";
  return result;
}

void TakeItemEvent::OnFireSuccess(WorldState* worldState)
{
  const auto mark = sourceRefr->AsActor();
  const auto markId = mark && mark->IsCreatedAsPlayer() ? mark->GetFormId() : 0;
  const auto actorId = actor->GetFormId();
  sourceRefr->RemoveItems({ entry }, actor);
  if (markId == 0 || markId == actorId || entry.count == 0) {
    return;
  }

  // This event is server-only. Client custom events must start with '_'.
  CustomEvent completed(
    markId, "onRobberyCompleted",
    nlohmann::json::array({ actorId, entry.baseId, entry.count }).dump());
  completed.Fire(worldState);
}
