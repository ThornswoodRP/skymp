#include "PutItemEvent.h"

#include "MpActor.h"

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
  result += std::to_string(entry.count); // TODO: implement extra data
  result += "]";
  return result;
}

void PutItemEvent::OnFireSuccess(WorldState*)
{
  std::vector<Inventory::Entry> entries = { entry };
  actor->RemoveItems(entries, sourceRefr);
}

// THORNSWOOD PATCH (Thornswood #8300, #4916). The client moves the item on
// its own screen first and asks after (containersService.ts, the drop
// service). When the gamemode refuses the move, the server's inventory never
// changed, so the actor is sent their inventory as the server holds it, the
// same message a move that goes through sends, and the item is back where it
// was. The server undoes what it refused, as ReadBookEvent::OnFireBlocked and
// CraftService::SendInventoryBack do; no gamemode resends it.
void PutItemEvent::OnFireBlocked(WorldState*)
{
  actor->SendInventoryUpdate();
}
