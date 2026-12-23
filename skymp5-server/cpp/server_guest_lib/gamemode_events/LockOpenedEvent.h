#pragma once
#include "GameModeEvent.h"
#include <cstdint>

// THORNSWOOD (Thornswood #9062). A person opened a lock the server keeps,
// with its key, with a lockpick, or (Thornswood #9672) with a spell whose
// perk opens it (MpObjectReference::OpenLock), raised once
// the lock is open for everybody. The gamemode cannot see a pick any other
// way: the lockpicking game runs in the person's own game, and the server
// only hears that the lock opened there.
//
// It reports and cannot refuse: the lock is already open.
class LockOpenedEvent : public GameModeEvent
{
public:
  enum class How
  {
    kKey,
    kLockpick,
    kSpell
  };

  LockOpenedEvent(uint32_t refrId_, uint32_t actorId_, How how_);

  const char* GetName() const override;

  // [refrId, actorId, how]: the reference whose lock opened (the half the
  // person was at), who opened it, and "key", "lockpick" or "spell".
  std::string GetArgumentsJsonArray() const override;

private:
  void OnFireBlocked(WorldState* worldState) override;
  void OnFireSuccess(WorldState* worldState) override;

  uint32_t refrId = 0;
  uint32_t actorId = 0;
  How how = How::kLockpick;
};
