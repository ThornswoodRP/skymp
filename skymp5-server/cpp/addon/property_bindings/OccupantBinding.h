#pragma once
#include "PropertyBinding.h"

// THORNSWOOD (Thornswood #10249). The form id of whoever has a container
// open, or 0. See MpObjectReference::GetOccupantHere.
class OccupantBinding : public PropertyBinding
{
public:
  std::string GetPropertyName() const override { return "occupant"; }
  Napi::Value Get(Napi::Env env, ScampServer& scampServer,
                  uint32_t formId) override;
};
