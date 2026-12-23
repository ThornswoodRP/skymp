#pragma once
#include "IPapyrusClass.h"

// THORNSWOOD (Thornswood #9919)
class PapyrusActorBase final : public IPapyrusClass<PapyrusActorBase>
{
public:
  const char* GetName() override { return "ActorBase"; }

  VarValue GetRace(VarValue self, const std::vector<VarValue>& arguments);

  void Register(VirtualMachine& vm,
                std::shared_ptr<IPapyrusCompatibilityPolicy> policy) override;
};
