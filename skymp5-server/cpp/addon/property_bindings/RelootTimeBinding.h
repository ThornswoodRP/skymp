#pragma once
#include "PropertyBinding.h"

// THORNSWOOD (Thornswood #8918). How long, in seconds, until a reference
// comes back after it is used: the gamemode sets it on a reference
// destruction took to a stage, from the place's rest
// (MpObjectReference::DamageObject, DoReloot).
class RelootTimeBinding : public PropertyBinding
{
public:
  std::string GetPropertyName() const override { return "relootTime"; }
  Napi::Value Get(Napi::Env env, ScampServer& scampServer,
                  uint32_t formId) override;
  void Set(Napi::Env env, ScampServer& scampServer, uint32_t formId,
           Napi::Value newValue) override;
};
