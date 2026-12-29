#pragma once
#include "CIString.h"
#include "Structures.h"
#include <MakeID.h>
#include <functional>
#include <map>
#include <set>
#include <utility>

using NativeFunction =
  std::function<VarValue(VarValue self, std::vector<VarValue> arguments)>;

class VirtualMachine;

class StackIdHolder
{
public:
  StackIdHolder(VirtualMachine& vm_);
  ~StackIdHolder();
  int32_t GetStackId() const;

  StackIdHolder& operator=(const StackIdHolder&) = delete;
  StackIdHolder(const StackIdHolder&) = delete;

private:
  int32_t stackId;
  std::shared_ptr<MakeID> makeId;
};

class StackDepthHolder
{
public:
  StackDepthHolder();

  size_t GetStackDepth() const;
  void IncreaseStackDepth();
  void DecreaseStackDepth();

  StackDepthHolder& operator=(const StackDepthHolder&) = delete;
  StackDepthHolder(const StackDepthHolder&) = delete;

private:
  size_t depth = 0;
};

struct StackData
{
  StackIdHolder stackIdHolder;
};

struct VmExceptionInfo
{
  std::string what;
  std::string sourcePex;
};

class VirtualMachine
{
  friend class StackIdHolder;

public:
  using OnEnter = std::function<void(const StackData&)>;
  using MissingScriptHandler =
    std::function<std::optional<PexScript::Lazy>(std::string)>;

  struct ScriptInfo
  {
    std::string name;
    std::shared_ptr<IVariablesHolder> vars;
  };

  VirtualMachine(const std::vector<PexScript::Lazy>& loadedScripts);
  VirtualMachine(const std::vector<std::shared_ptr<PexScript>>& loadedScripts);

  void SetMissingScriptHandler(const MissingScriptHandler& handler);

  void AddObject(std::shared_ptr<IGameObject> self,
                 const std::vector<ScriptInfo>& scripts);

  // THORNSWOOD (Thornswood #8379). The machine lets go of the object it was
  // given in AddObject. The object goes once nothing else holds it; a
  // function of its scripts that is still running or waiting on a latent
  // call holds it until that function returns.
  void RemoveObject(const std::shared_ptr<IGameObject>& self);

  void RegisterFunction(const std::string& className,
                        const std::string& functionName,
                        const FunctionType& type, const NativeFunction& fn);

  void SendEvent(std::shared_ptr<IGameObject> self, const char* eventName,
                 const std::vector<VarValue>& arguments,
                 OnEnter enter = nullptr);

  void SendEvent(ActivePexInstance* instance, const char* eventName,
                 const std::vector<VarValue>& arguments);

  VarValue CallMethod(IGameObject* self, const char* methodName,
                      std::vector<VarValue>& arguments,
                      std::shared_ptr<StackData> stackData = nullptr,
                      const std::vector<std::shared_ptr<ActivePexInstance>>*
                        activePexInstancesOverride = nullptr,
                      const ActivePexInstance* caller = nullptr);

  // THORNSWOOD (Thornswood #9919). A property of the game's own scripts read
  // on an object that has none of its own by that name: the engine answers
  // it (Actor.CritStage_DisintegrateStart, GlobalVariable.Value). Registered
  // as the method "get <name>" of its class. No value: nobody answers it.
  std::optional<VarValue> GetNativeProperty(
    IGameObject* self, const std::string& propertyName,
    const std::shared_ptr<StackData>& stackData);

  VarValue CallStatic(const std::string& className,
                      const std::string& functionName,
                      std::vector<VarValue>& arguments,
                      std::shared_ptr<StackData> stackData = nullptr);

  PexScript::Lazy GetPexByName(const std::string& name) const;

  std::shared_ptr<ActivePexInstance> CreateActivePexInstance(
    const std::string& pexScriptName, VarValue activeInstanceOwner,
    const std::shared_ptr<IVariablesHolder>& mapForFillProperties,
    const std::string& childrenName);

  bool IsNativeFunctionByNameExisted(const std::string& name) const;

  std::set<CIString> ListClasses() const;
  CIString GetBaseClass(const CIString& className) const;
  std::set<CIString> ListStaticFunctions(const CIString& className) const;
  std::set<CIString> ListMethods(const CIString& className) const;
  NativeFunction GetFunctionImplementation(const CIString& className,
                                           const CIString& functionName,
                                           bool isStatic) const;
  bool DynamicCast(const VarValue& object, const CIString& className) const;

private:
  // The part of a script, or of a script it extends, that handles an event in
  // the state the script is in, or null when none does.
  std::pair<ActivePexInstance*, FunctionInfo> FindEventHandler(
    ActivePexInstance* instance, const char* eventName);

  // The script a static call runs in, or null when it can't be run.
  std::shared_ptr<ActivePexInstance> GetInstanceForStaticCalls(
    const std::string& className, const std::string& functionName);

  CIMap<PexScript::Lazy> allLoadedScripts;

  CIMap<CIMap<NativeFunction>> nativeFunctions, nativeStaticFunctions;

  std::map<std::string, std::shared_ptr<ActivePexInstance>>
    instancesForStaticCalls;

  std::set<std::shared_ptr<IGameObject>> gameObjectsHolder;

  MissingScriptHandler missingScriptHandler;

  std::shared_ptr<MakeID> stackIdMaker;
};
