#pragma once
#include "IPapyrusClass.h"

// THORNSWOOD (Thornswood #8376). GlobalVariable's natives, over the world's
// global variables, which the conditions of a quest's log entries read too.
// GetValueInt, SetValueInt and Mod are written in Papyrus over these two.
class PapyrusGlobalVariable final
  : public IPapyrusClass<PapyrusGlobalVariable>
{
public:
  const char* GetName() override { return "GlobalVariable"; }

  VarValue GetValue(VarValue self, const std::vector<VarValue>& arguments);
  VarValue SetValue(VarValue self, const std::vector<VarValue>& arguments);

  void Register(VirtualMachine& vm,
                std::shared_ptr<IPapyrusCompatibilityPolicy> policy) override;

private:
  // The global's form id, or 0 when self is not a global.
  uint32_t GlobalId(const VarValue& self) const;
};
