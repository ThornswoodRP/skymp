#pragma once
#include "GameModeEvent.h"
#include <cstdint>

// Thornswood #8899. Only the owner can report a landing. The loss is
// the portion of maximum health the server accepted for that fall alone.
class FallDamageEvent final : public GameModeEvent
{
public:
  FallDamageEvent(uint32_t actorId_, double loss_)
    : actorId(actorId_)
    , loss(loss_)
  {
  }

  const char* GetName() const override;
  std::string GetArgumentsJsonArray() const override;

private:
  void OnFireSuccess(WorldState*) override {}

  uint32_t actorId;
  double loss;
};
