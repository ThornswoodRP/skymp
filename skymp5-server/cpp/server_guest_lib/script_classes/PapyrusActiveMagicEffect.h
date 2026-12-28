#pragma once
#include "IPapyrusClass.h"

class ActiveMagicEffectGameObject;

// THORNSWOOD (Thornswood #8191). ActiveMagicEffect's natives on the server's
// active magic effects (MagicEffectScripts.h). There were none.
class PapyrusActiveMagicEffect final
  : public IPapyrusClass<PapyrusActiveMagicEffect>
{
public:
  const char* GetName() override { return "ActiveMagicEffect"; }

  VarValue GetTargetActor(VarValue self,
                          const std::vector<VarValue>& arguments);
  VarValue GetCasterActor(VarValue self,
                          const std::vector<VarValue>& arguments);
  VarValue GetBaseObject(VarValue self, const std::vector<VarValue>& arguments);
  VarValue GetMagnitude(VarValue self, const std::vector<VarValue>& arguments);
  VarValue GetDuration(VarValue self, const std::vector<VarValue>& arguments);
  VarValue Dispel(VarValue self, const std::vector<VarValue>& arguments);
  VarValue RegisterForSingleUpdate(VarValue self,
                                   const std::vector<VarValue>& arguments);
  VarValue RegisterForUpdate(VarValue self,
                             const std::vector<VarValue>& arguments);
  // Thornswood #10588
  VarValue RegisterForAnimationEvent(VarValue self,
                                     const std::vector<VarValue>& arguments);
  VarValue UnregisterForAnimationEvent(VarValue self,
                                       const std::vector<VarValue>& arguments);
  VarValue UnregisterForUpdate(VarValue self,
                               const std::vector<VarValue>& arguments);

  void Register(VirtualMachine& vm,
                std::shared_ptr<IPapyrusCompatibilityPolicy> policy) override;

private:
  ActiveMagicEffectGameObject* EffectOf(const VarValue& self) const;
  VarValue ActorById(uint32_t formId) const;
};
