#pragma once
#include "GameModeEvent.h"

class MpActor;
class MpObjectReference;

#include "Inventory.h"

class TakeItemEvent : public GameModeEvent
{
public:
  TakeItemEvent(MpActor* actor_, MpObjectReference* sourceRefr,
                const Inventory::Entry& entry_, bool shown_);

  const char* GetName() const override;

  // [sourceRefrId, actorId, baseId, count, owner, entry, shown]: owner is who
  // the item is taken from, the owner it will carry in actorId's pack
  // (Thornswood #9080, MpObjectReference::OwnerOfTaken), or 0 when it is no
  // theft. entry is the stack asked for, as mp.get(sourceRefrId, 'inventory')
  // writes it, with count of it: its name, wear and enchantment say which of
  // two stacks of one item it is. shown is true for goods shown to actorId
  // alone, which the container does not hold (Thornswood #10249,
  // MpObjectReference::SetGoodsShownTo).
  std::string GetArgumentsJsonArray() const override;

private:
  void OnFireSuccess(WorldState* worldState) override;

  MpActor* actor = nullptr;
  MpObjectReference* sourceRefr = nullptr;
  const Inventory::Entry& entry;
  bool shown = false;
  uint32_t owner = 0;
};
