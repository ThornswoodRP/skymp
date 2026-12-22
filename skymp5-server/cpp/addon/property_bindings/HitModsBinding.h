#pragma once
#include "PropertyBinding.h"

// Thornswood #9823. What the skill tree's perks do to a hit an actor deals
// or takes (MpActor::SetGamemodeHitMods, HitMods.h): an object of the names
// HitMods::Names() lists to numbers, written whole. It reads back what was
// written; an actor with none reads {}. A name the engine does not have, a
// number that is not finite and one under 0 are refused with a throw, and
// the actor keeps what it had.
class HitModsBinding : public PropertyBinding
{
public:
  std::string GetPropertyName() const override { return "hitMods"; }
  Napi::Value Get(Napi::Env env, ScampServer& scampServer,
                  uint32_t formId) override;
  void Set(Napi::Env env, ScampServer& scampServer, uint32_t formId,
           Napi::Value newValue) override;
};
