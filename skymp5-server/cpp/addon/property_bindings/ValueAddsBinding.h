#pragma once
#include "PropertyBinding.h"

// Thornswood #8416. What the gamemode puts on an actor's values, on top of
// what the server reads itself, for the server's hits
// (MpActor::SetGamemodeValueAdds, ActorCombatValues): an object of value
// names (the engine's own, case ignored) to numbers, written whole. It reads
// back what was written, every name in the engine's own spelling; an actor
// with none reads {}. A name the engine does not have is refused with a
// throw, and the actor keeps what it had.
class ValueAddsBinding : public PropertyBinding
{
public:
  std::string GetPropertyName() const override { return "valueAdds"; }
  Napi::Value Get(Napi::Env env, ScampServer& scampServer,
                  uint32_t formId) override;
  void Set(Napi::Env env, ScampServer& scampServer, uint32_t formId,
           Napi::Value newValue) override;
};
