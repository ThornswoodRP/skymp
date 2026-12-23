#pragma once
#include "GameModeEvent.h"
#include <cstdint>

// THORNSWOOD (Thornswood #6272). What a pickup gave and to whom: raised once
// for each stack a reference put into its activation source's inventory
// (MpObjectReference::GivePickupItemsToActivationSource), after it is there.
// A pickup reached the gamemode only as onActivate, which carries no item and
// no count, so the gamemode could not tell gold picked up off the ground.
//
// It reports and cannot refuse: the items are already given. A pickup is
// refused at onActivate, which is raised before anything moves.
class PickUpItemEvent : public GameModeEvent
{
public:
  PickUpItemEvent(uint32_t refrId_, uint32_t actorId_, uint32_t baseId_,
                  uint32_t count_, uint32_t droppedBy_, uint32_t owner_ = 0);

  const char* GetName() const override;

  // [refrId, actorId, baseId, count, droppedBy, owner]: the reference picked
  // up, who took it, what and how many, the character who dropped it there
  // (0 when nobody did: a reference of the load order, a harvest, a placed
  // one), and who it was taken from, the owner it carries in actorId's pack
  // (Thornswood #9080, MpObjectReference::OwnerOfTaken), or 0 when it is no
  // theft.
  std::string GetArgumentsJsonArray() const override;

private:
  void OnFireBlocked(WorldState* worldState) override;
  void OnFireSuccess(WorldState* worldState) override;

  uint32_t refrId = 0;
  uint32_t actorId = 0;
  uint32_t baseId = 0;
  uint32_t count = 0;
  uint32_t droppedBy = 0;
  uint32_t owner = 0;
};
