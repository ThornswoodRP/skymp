#pragma once
#include "IPapyrusClass.h"

// THORNSWOOD (Thornswood #5035). The natives of the game's Math script and
// the ones SKSE adds to it. Angles are in degrees, as the game has them.
class PapyrusMath final : public IPapyrusClass<PapyrusMath>
{
public:
  const char* GetName() override { return "Math"; }

  VarValue Abs(VarValue self, const std::vector<VarValue>& arguments);
  VarValue Sqrt(VarValue self, const std::vector<VarValue>& arguments);
  VarValue Pow(VarValue self, const std::vector<VarValue>& arguments);
  VarValue Floor(VarValue self, const std::vector<VarValue>& arguments);
  VarValue Ceiling(VarValue self, const std::vector<VarValue>& arguments);
  VarValue Sin(VarValue self, const std::vector<VarValue>& arguments);
  VarValue Cos(VarValue self, const std::vector<VarValue>& arguments);
  VarValue Tan(VarValue self, const std::vector<VarValue>& arguments);
  VarValue Asin(VarValue self, const std::vector<VarValue>& arguments);
  VarValue Acos(VarValue self, const std::vector<VarValue>& arguments);
  VarValue Atan(VarValue self, const std::vector<VarValue>& arguments);
  VarValue DegreesToRadians(VarValue self,
                            const std::vector<VarValue>& arguments);
  VarValue RadiansToDegrees(VarValue self,
                            const std::vector<VarValue>& arguments);

  // SKSE's
  VarValue LeftShift(VarValue self, const std::vector<VarValue>& arguments);
  VarValue RightShift(VarValue self, const std::vector<VarValue>& arguments);
  VarValue LogicalAnd(VarValue self, const std::vector<VarValue>& arguments);
  VarValue LogicalOr(VarValue self, const std::vector<VarValue>& arguments);
  VarValue LogicalXor(VarValue self, const std::vector<VarValue>& arguments);
  VarValue LogicalNot(VarValue self, const std::vector<VarValue>& arguments);
  VarValue Log(VarValue self, const std::vector<VarValue>& arguments);

  void Register(VirtualMachine& vm,
                std::shared_ptr<IPapyrusCompatibilityPolicy> policy) override;
};
