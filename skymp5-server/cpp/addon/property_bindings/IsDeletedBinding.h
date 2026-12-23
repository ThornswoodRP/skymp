#pragma once
#include "PropertyBinding.h"

// THORNSWOOD (Thornswood #9889). Whether a reference was deleted while the
// server runs (ObjectReference.Delete): it is off the grid and nobody sees
// it, but it stays in the server's memory until it is destroyed. A magic
// effect's script deletes the creature it placed when the effect ends, and
// the gamemode asks this to let go of it. Read only: deleting is Delete's.
class IsDeletedBinding : public PropertyBinding
{
public:
  std::string GetPropertyName() const override { return "isDeleted"; }
  Napi::Value Get(Napi::Env env, ScampServer& scampServer,
                  uint32_t formId) override;
};
