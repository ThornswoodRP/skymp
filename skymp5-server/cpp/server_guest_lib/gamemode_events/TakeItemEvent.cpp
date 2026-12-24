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
  , owner(sourceRefr_->OwnerOfTaken(entry_, *actor_, false))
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
  result += std::to_string(entry.count);
  result += ",";
  result += std::to_string(owner);
  result += ",";
  result += Inventory::EntryToGamemodeJson(entry).dump();
  result += "]";
  return result;
}

void TakeItemEvent::OnFireSuccess(WorldState* worldState)
{
  const auto mark = sourceRefr->AsActor();
  const auto markId = mark && mark->IsCreatedAsPlayer() ? mark->GetFormId() : 0;
  const auto actorId = actor->GetFormId();
  // Thornswood #9080: the item arrives with who it was taken from.
  auto* source = sourceRefr;
  auto* taker = actor;
  sourceRefr->RemoveItems({ entry }, actor,
                          [source, taker](Inventory::Entry& arriving) {
                            const auto owner =
                              source->OwnerOfTaken(arriving, *taker, false);
                            arriving.owner = owner
                              ? std::optional<uint32_t>(owner)
                              : std::nullopt;
                          });
  if (entry.count == 0) {
    return;
  }

  // Server-only completion. A gamemode must not announce a speculative
  // pickup before RemoveItems has committed the transfer.
  CustomEvent loot(
    actorId, "onLootTaken",
    nlohmann::json::array({ sourceRefr->GetFormId(), entry.baseId, entry.count })
      .dump());
  loot.Fire(worldState);

  if (markId == 0 || markId == actorId) {
    return;
  }

  // This event is server-only. Client custom events must start with '_'.
  CustomEvent completed(
    markId, "onRobberyCompleted",
    nlohmann::json::array({ actorId, entry.baseId, entry.count }).dump());
  completed.Fire(worldState);
}
