#pragma once
#include "IPapyrusClass.h"

// THORNSWOOD (Thornswood #9919)
class PapyrusSpell final : public IPapyrusClass<PapyrusSpell>
{
public:
  const char* GetName() override { return "Spell"; }

  VarValue Cast(VarValue self, const std::vector<VarValue>& arguments);

  // Thornswood #10588
  VarValue IsHostile(VarValue self, const std::vector<VarValue>& arguments);

  void Register(VirtualMachine& vm,
                std::shared_ptr<IPapyrusCompatibilityPolicy> policy) override;
};
