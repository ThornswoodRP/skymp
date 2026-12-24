#pragma once
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "FunctionCode.h"
#include "FunctionInfo.h"
#include "IVariablesHolder.h"
#include "PexScript.h"
#include "Promise.h"
#include "VarValue.h"

class VirtualMachine;
class StackData;

// THORNSWOOD (Thornswood #8379). Always owned by a shared_ptr, so a running
// function can hold its own script.
class ActivePexInstance
  : public std::enable_shared_from_this<ActivePexInstance>
{
public:
  using Local = std::pair<std::string, VarValue>;

  ActivePexInstance();
  ActivePexInstance(
    PexScript::Lazy sourcePex,
    const std::shared_ptr<IVariablesHolder>& mapForFillProperties,
    VirtualMachine* parentVM, VarValue activeInstanceOwner,
    std::string childrenName);

  // TODO(#xyz): return const&
  FunctionInfo GetFunctionByName(const char* name,
                                 std::string stateName) const;

  VarValue& GetVariableValueByName(std::vector<Local>* optional,
                                   std::string name);

  VarValue& GetIndentifierValue(std::vector<Local>& locals, VarValue& value,
                                bool treatStringsAsIdentifiers = false);

  VarValue StartFunction(const FunctionInfo& function,
                         std::vector<VarValue>& arguments,
                         std::shared_ptr<StackData> stackData);

  static uint8_t GetTypeByName(std::string typeRef);
  std::string GetActiveStateName() const;

  bool IsValid() const { return _IsValid; };

  const std::string& GetSourcePexName() const;

  const std::shared_ptr<ActivePexInstance> GetParentInstance() const
  {
    return parentInstance;
  };

  // THORNSWOOD (Thornswood #8402). Where this script's variables and state
  // are held, the same holder for the scripts it extends: the server saves
  // them from it and gives them back to it after a restart.
  const std::shared_ptr<IVariablesHolder>& GetVariablesHolder() const
  {
    return variables;
  }

  static uint8_t GetArrayElementType(uint8_t type);
  static uint8_t GetArrayTypeByElementType(uint8_t type);

  static void CastObjectToObject(const VirtualMachine& vm, VarValue* result,
                                 VarValue* scriptToCastOwner);

private:
  struct ExecutionContext;

  std::vector<std::pair<uint8_t, std::vector<VarValue*>>>
  TransformInstructions(std::vector<FunctionCode::Instruction>& sourceOpCode,
                        std::shared_ptr<std::vector<Local>> locals);

  std::shared_ptr<std::vector<ActivePexInstance::Local>> MakeLocals(
    const FunctionInfo& function, const std::vector<VarValue>& arguments);

  VarValue ExecuteAll(
    ExecutionContext& ctx,
    std::optional<VarValue> previousCallResult = std::nullopt) noexcept;

  void ExecuteOpCode(ExecutionContext* ctx, uint8_t op,
                     const std::vector<VarValue*>& arguments) noexcept;

  bool EnsureCallResultIsSynchronous(const VarValue& callResult,
                                     ExecutionContext* ctx);

  Object::PropInfo* GetProperty(const ActivePexInstance& scriptInstance,
                                std::string nameProperty, uint8_t flag);

  // The script, from this one on towards the ones it extends, that declares
  // the property, or null.
  static std::shared_ptr<ActivePexInstance> FindDeclaring(
    std::shared_ptr<ActivePexInstance> instance,
    const std::string& propertyName);

  bool HasParent(ActivePexInstance* script, std::string castToTypeName);
  bool HasChild(ActivePexInstance* script, std::string castToTypeName);

  std::shared_ptr<ActivePexInstance> FillParentInstance(
    std::string nameNeedScript, VarValue activeInstanceOwner,
    const std::shared_ptr<IVariablesHolder>& mapForFillProperties);

  static VarValue TryCastToBaseClass(
    const VirtualMachine& vm, const std::string& resultTypeName,
    VarValue* scriptToCastOwner, std::vector<std::string>& outClassesStack);

  static VarValue TryCastMultipleInheritance(const VirtualMachine& vm,
                                             const std::string& resultTypeName,
                                             VarValue* scriptToCastOwner);

  VarValue& ResetNoneVarAndReturn();

  // THORNSWOOD (Thornswood #8379). What a running function keeps alive: this
  // script and the object it runs on.
  struct RunHold
  {
    std::shared_ptr<ActivePexInstance> instance;
    std::shared_ptr<IGameObject> owner;
  };
  RunHold HoldWhileRunning();

  bool _IsValid = false;

  std::string childrenName;

  PexScript::Lazy sourcePex;
  VirtualMachine* parentVM = nullptr;

  VarValue activeInstanceOwner = VarValue::None();

  std::shared_ptr<ActivePexInstance> parentInstance;

  std::shared_ptr<IVariablesHolder> variables;
  // By name. References to its values stay good as it grows.
  std::unordered_map<std::string, VarValue> identifiersValueNameCache;

  uint64_t promiseIdx = 0;
  std::map<uint64_t, std::shared_ptr<Viet::Promise<VarValue>>> promises;

  VarValue noneVar = VarValue::None();
};
