#include "PapyrusGlobalVariable.h"

#include "GlobalVariables.h"
#include "WorldState.h"
#include "libespm/GLOB.h"
#include "script_objects/EspmGameObject.h"
#include <spdlog/spdlog.h>

uint32_t PapyrusGlobalVariable::GlobalId(const VarValue& self) const
{
  const auto& record = GetRecordPtr(self);
  if (!record.rec || record.rec->GetType() != espm::GLOB::kType) {
    return 0;
  }
  return record.ToGlobalId(record.rec->GetId());
}

VarValue PapyrusGlobalVariable::GetValue(
  VarValue self, const std::vector<VarValue>& arguments)
{
  auto worldState =
    compatibilityPolicy ? compatibilityPolicy->GetWorldState() : nullptr;
  const uint32_t id = GlobalId(self);
  if (!worldState || !id) {
    spdlog::error("GlobalVariable.GetValue - self is not a global variable");
    return VarValue(0.0);
  }
  auto value = worldState->GetGlobalVariables().Get(id);
  return VarValue(static_cast<double>(value.value_or(0.f)));
}

VarValue PapyrusGlobalVariable::SetValue(
  VarValue self, const std::vector<VarValue>& arguments)
{
  if (arguments.size() < 1) {
    throw std::runtime_error("GlobalVariable.SetValue requires one argument");
  }
  auto worldState =
    compatibilityPolicy ? compatibilityPolicy->GetWorldState() : nullptr;
  const uint32_t id = GlobalId(self);
  if (!worldState || !id) {
    spdlog::error("GlobalVariable.SetValue - self is not a global variable");
    return VarValue::None();
  }
  worldState->GetGlobalVariables().Set(
    id, static_cast<float>(static_cast<double>(arguments[0])));
  return VarValue::None();
}

void PapyrusGlobalVariable::Register(
  VirtualMachine& vm, std::shared_ptr<IPapyrusCompatibilityPolicy> policy)
{
  compatibilityPolicy = policy;
  AddMethod(vm, "GetValue", &PapyrusGlobalVariable::GetValue);
  AddMethod(vm, "SetValue", &PapyrusGlobalVariable::SetValue);
  // THORNSWOOD (Thornswood #9919). The Value property.
  AddMethod(vm, "get Value", &PapyrusGlobalVariable::GetValue);
}
