#include "PutItemEvent.h"

#include "MpActor.h"
#include <nlohmann/json.hpp>

PutItemEvent::PutItemEvent(MpActor* actor_, MpObjectReference* sourceRefr_,
                           const Inventory::Entry& entry_)
  : actor(actor_)
  , sourceRefr(sourceRefr_)
  , entry(entry_)
{
}

const char* PutItemEvent::GetName() const
{
  return "onPutItem";
}

std::string PutItemEvent::GetArgumentsJsonArray() const
{
  std::string result;
  result += "[";
  result += std::to_string(sourceRefr->GetFormId());
  result += ",";
  result += std::to_string(actor->GetFormId());
  result += ",";
  result += std::to_string(entry.baseId);
  result += ",";
  result += std::to_string(entry.count);
  result += ",";
  result += Inventory::EntryToGamemodeJson(entry).dump();
  result += "]";
  return result;
}

void PutItemEvent::OnFireSuccess(WorldState*)
{
  std::vector<Inventory::Entry> entries = { entry };
  // Thornswood #9080: what is put in somebody else's chest stays the
  // putter's (MpObjectReference::OwnerOfPut).
  actor->RemoveItems(entries, sourceRefr, sourceRefr->ArrivalOfPut(*actor));
}
