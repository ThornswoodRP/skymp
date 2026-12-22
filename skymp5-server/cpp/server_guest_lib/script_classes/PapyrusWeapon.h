#pragma once
#include "IPapyrusClass.h"

// THORNSWOOD (Thornswood #8493)
class PapyrusWeapon final : public IPapyrusClass<PapyrusWeapon>
{
public:
  const char* GetName() override { return "Weapon"; }

  VarValue Fire(VarValue self, const std::vector<VarValue>& arguments);

  void Register(VirtualMachine& vm,
                std::shared_ptr<IPapyrusCompatibilityPolicy> policy) override;
};
