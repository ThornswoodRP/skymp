#pragma once
#include "PropertyBinding.h"

// THORNSWOOD (Thornswood #9062). A reference's lock as the server keeps it
// (MpObjectReference::IsLocked). Setting it shuts or opens the lock for
// everybody, as a script's Lock does.
class IsLockedBinding : public PropertyBinding
{
public:
  std::string GetPropertyName() const override { return "isLocked"; }
  Napi::Value Get(Napi::Env env, ScampServer& scampServer,
                  uint32_t formId) override;
  void Set(Napi::Env env, ScampServer& scampServer, uint32_t formId,
           Napi::Value newValue) override;
};
