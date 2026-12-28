#pragma once
#include "PropertyBinding.h"

class SpellHoldEvent;

// Thornswood #10534. Readable and writable only inside an onSpellHold handler
// for the same target: how many seconds the spell being asked about holds it,
// 0 for not at all. Anywhere else it reads 0 and a write is refused.
class SpellHoldSecondsBinding : public PropertyBinding
{
public:
  std::string GetPropertyName() const override { return "spellHoldSeconds"; }
  Napi::Value Get(Napi::Env env, ScampServer& scampServer,
                  uint32_t formId) override;
  void Set(Napi::Env env, ScampServer& scampServer, uint32_t formId,
           Napi::Value newValue) override;

private:
  // The innermost onSpellHold being asked about this target, or nullptr.
  static SpellHoldEvent* FindEvent(ScampServer& scampServer, uint32_t formId);
};
