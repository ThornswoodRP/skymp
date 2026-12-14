#pragma once
#include "PropertyBinding.h"

// THORNSWOOD (Thornswood #9062). Whether the gamemode holds a reference's
// lock (MpObjectReference::SetLockHeldByGamemode): Thornswood's claimed
// buildings and jail cells lock their doors per person. Not saved; the
// gamemode sets it again at every start.
class LockHeldByGamemodeBinding : public PropertyBinding
{
public:
  std::string GetPropertyName() const override { return "lockHeldByGamemode"; }
  Napi::Value Get(Napi::Env env, ScampServer& scampServer,
                  uint32_t formId) override;
  void Set(Napi::Env env, ScampServer& scampServer, uint32_t formId,
           Napi::Value newValue) override;
};
