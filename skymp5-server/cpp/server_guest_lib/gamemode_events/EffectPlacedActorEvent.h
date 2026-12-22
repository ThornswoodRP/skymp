#pragma once
#include "GameModeEvent.h"
#include <cstdint>

// THORNSWOOD (Thornswood #9889). The script of a magic effect placed an actor
// (ObjectReference.PlaceActorAtMe or PlaceAtMe): the copy Odin's Simulacrum
// makes of whoever it hits, the dead wolf its Exhume Wolf digs up, the ice
// wolves of Dawnguard's werewolf howl. The effect's record names no creature,
// so the gamemode learns of it here. Raised once the actor is in the world
// and before anybody is told about it, so what a listener sets is in the
// first message about it.
//
// It reports and cannot refuse: the script goes on with the actor it placed.
class EffectPlacedActorEvent : public GameModeEvent
{
public:
  EffectPlacedActorEvent(uint32_t actorId_, uint32_t casterId_,
                         uint32_t targetId_, uint32_t effectId_,
                         float durationSeconds_);

  const char* GetName() const override;

  // [actorId, casterId, targetId, effectId, durationSeconds]: what was
  // placed, who cast the effect and who it is on, the effect's magic effect,
  // and how long the effect lasts (0: it ends at once).
  std::string GetArgumentsJsonArray() const override;

private:
  void OnFireSuccess(WorldState* worldState) override;

  uint32_t actorId = 0;
  uint32_t casterId = 0;
  uint32_t targetId = 0;
  uint32_t effectId = 0;
  float durationSeconds = 0.f;
};
