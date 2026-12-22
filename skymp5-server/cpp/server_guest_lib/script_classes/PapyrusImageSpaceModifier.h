#pragma once
#include "IPapyrusClass.h"

// THORNSWOOD (Thornswood #9919). What tints or blurs the screen of the one
// whose game it is: on a server, the person the script runs for
// (Game.GetPlayer).
class PapyrusImageSpaceModifier final
  : public IPapyrusClass<PapyrusImageSpaceModifier>
{
public:
  const char* GetName() override { return "ImageSpaceModifier"; }

  VarValue Apply(VarValue self, const std::vector<VarValue>& arguments);
  VarValue Remove(VarValue self, const std::vector<VarValue>& arguments);

  void Register(VirtualMachine& vm,
                std::shared_ptr<IPapyrusCompatibilityPolicy> policy) override;
};
