#pragma once
#include "PropertyBinding.h"

// THORNSWOOD (Thornswood #9062). A latch on one half of a load door
// (MpObjectReference::HasLockLatch): a press on it goes through while the
// lock is shut and leaves the lock shut. The gamemode sets it on a
// building's ways out, so its lock keeps people out and never shuts them in.
class LockLatchBinding : public PropertyBinding
{
public:
  std::string GetPropertyName() const override { return "lockLatch"; }
  Napi::Value Get(Napi::Env env, ScampServer& scampServer,
                  uint32_t formId) override;
  void Set(Napi::Env env, ScampServer& scampServer, uint32_t formId,
           Napi::Value newValue) override;
};
