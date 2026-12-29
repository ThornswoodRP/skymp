#pragma once
#include "PropertyBinding.h"

class BlowEvent;

// Thornswood #10530. Readable and writable only inside an onBlow handler for
// the same target: the health points the hit being asked about takes, 0 or
// more. Anywhere else it reads 0 and a write is refused.
class BlowDamageBinding : public PropertyBinding
{
public:
  std::string GetPropertyName() const override { return "blowDamage"; }
  Napi::Value Get(Napi::Env env, ScampServer& scampServer,
                  uint32_t formId) override;
  void Set(Napi::Env env, ScampServer& scampServer, uint32_t formId,
           Napi::Value newValue) override;

private:
  // The innermost onBlow being asked about this target, or nullptr.
  static BlowEvent* FindBlowEvent(ScampServer& scampServer, uint32_t formId);
};
