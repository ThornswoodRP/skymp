#include "papyrus-vm/VirtualMachine.h"
#include "papyrus-vm/Utils.h"
#include <algorithm>
#include <cassert>
#include <spdlog/spdlog.h>
#include <sstream>
#include <stdexcept>

namespace {
constexpr uint32_t g_maxStackId = 100'000;
}

VirtualMachine::VirtualMachine(
  const std::vector<PexScript::Lazy>& loadedScripts)
{
  stackIdMaker.reset(new MakeID(g_maxStackId));

  for (auto& script : loadedScripts) {
    allLoadedScripts[CIString{ script.source.begin(), script.source.end() }] =
      script;
  }
}

VirtualMachine::VirtualMachine(
  const std::vector<std::shared_ptr<PexScript>>& loadedScripts)
{
  stackIdMaker.reset(new MakeID(g_maxStackId));

  for (auto& script : loadedScripts) {
    allLoadedScripts[CIString{ script->source.begin(),
                               script->source.end() }] = {
      script->source, [script] { return script; }
    };
  }
}

void VirtualMachine::SetMissingScriptHandler(
  const MissingScriptHandler& handler)
{
  this->missingScriptHandler = handler;
}

std::string ToLower(std::string s)
{
  std::transform(s.begin(), s.end(), s.begin(), tolower);
  return s;
}

void VirtualMachine::RegisterFunction(const std::string& className,
                                      const std::string& functionName,
                                      const FunctionType& type,
                                      const NativeFunction& fn)
{
  switch (type) {
    case FunctionType::GlobalFunction:

      nativeStaticFunctions[className.data()][functionName.data()] = fn;
      break;
    case FunctionType::Method:
      nativeFunctions[className.data()][functionName.data()] = fn;
      break;
  }
}

std::set<CIString> VirtualMachine::ListClasses() const
{
  std::set<CIString> result;

  for (auto& f : nativeStaticFunctions) {
    result.insert(f.first.data());
  }

  for (auto& f : nativeFunctions) {
    result.insert(f.first.data());
  }

  return result;
}

CIString VirtualMachine::GetBaseClass(const CIString& className) const
{
  auto it = allLoadedScripts.find(className);
  if (it != allLoadedScripts.end()) {
    return it->second.fn()->objectTable[0].parentClassName.data();
  }
  return CIString();
}

std::set<CIString> VirtualMachine::ListStaticFunctions(
  const CIString& className) const
{
  std::set<CIString> result;

  auto it = nativeStaticFunctions.find(className.data());
  if (it != nativeStaticFunctions.end()) {
    for (auto& f : it->second) {
      result.insert(f.first.data());
    }
  }

  return result;
}

std::set<CIString> VirtualMachine::ListMethods(const CIString& className) const
{
  std::set<CIString> result;

  auto it = nativeFunctions.find(className.data());
  if (it != nativeFunctions.end()) {
    for (auto& f : it->second) {
      result.insert(f.first.data());
    }
  }

  return result;
}

NativeFunction VirtualMachine::GetFunctionImplementation(
  const CIString& className, const CIString& functionName, bool isStatic) const
{

  if (!isStatic) {
    auto it = nativeFunctions.find(className.data());
    if (it != nativeFunctions.end()) {
      auto it2 = it->second.find(functionName.data());
      if (it2 != it->second.end()) {
        return it2->second;
      }
    }
  }

  if (isStatic) {
    auto it3 = nativeStaticFunctions.find(className.data());
    if (it3 != nativeStaticFunctions.end()) {
      auto it4 = it3->second.find(functionName.data());
      if (it4 != it3->second.end()) {
        return it4->second;
      }
    }
  }

  return nullptr;
}

bool VirtualMachine::DynamicCast(const VarValue& object,
                                 const CIString& className) const
{
  VarValue scriptToCastOwner = object;
  VarValue result;
  result.objectType = className.data();
  ActivePexInstance::CastObjectToObject(*this, &result, &scriptToCastOwner);

  if (static_cast<IGameObject*>(result) != nullptr) {
    return true;
  }

  return false;
}

void VirtualMachine::AddObject(std::shared_ptr<IGameObject> self,
                               const std::vector<ScriptInfo>& scripts)
{
  std::vector<std::shared_ptr<ActivePexInstance>> scriptsForObject;

  for (auto& s : scripts) {
    CIString ciNameNeedScript{ s.name.begin(), s.name.end() };
    auto it = allLoadedScripts.find(ciNameNeedScript);
    if (it != allLoadedScripts.end()) {
      auto scriptInstance = std::make_shared<ActivePexInstance>(
        it->second, s.vars, this, VarValue((IGameObject*)self.get()), "");
      scriptsForObject.push_back(scriptInstance);
    }
  }

  for (auto& script : scriptsForObject) {
    self->AddScript(script);
  }
  gameObjectsHolder.insert(self);
}

void VirtualMachine::SendEvent(std::shared_ptr<IGameObject> self,
                               const char* eventName,
                               const std::vector<VarValue>& arguments,
                               OnEnter enter)
{
  // THORNSWOOD (Thornswood #8379). A copy: an event may remove its own object
  // or its scripts, which must not change the list being walked.
  const auto instances = self->ListActivePexInstances();
  for (auto& scriptInstance : instances) {
    auto [handler, fn] = FindEventHandler(scriptInstance.get(), eventName);
    if (handler) {
      std::shared_ptr<StackData> stackData;
      stackData.reset(new StackData{ StackIdHolder{ *this } });
      if (enter) {
        enter(*stackData);
      }
      handler->StartFunction(fn, const_cast<std::vector<VarValue>&>(arguments),
                             stackData);
    }
  }
}

void VirtualMachine::SendEvent(ActivePexInstance* instance,
                               const char* eventName,
                               const std::vector<VarValue>& arguments)
{
  auto [handler, fn] = FindEventHandler(instance, eventName);
  if (handler) {
    std::shared_ptr<StackData> stackData;
    stackData.reset(new StackData{ StackIdHolder{ *this } });
    handler->StartFunction(fn, const_cast<std::vector<VarValue>&>(arguments),
                           stackData);
  }
}

// THORNSWOOD (Thornswood #10231). The game hands an event to the script's
// part for the state it is in, then to its empty-state part, then to the
// script it extends the same way, nearest first. Only the first part was
// looked at, so an event a script handles outside its states, or one its
// parent script handles (a trigger script that extends a base trigger, a
// quest script whose OnUpdate is in the base), was lost. A script and the
// scripts it extends share one set of variables, so one ::State.
std::pair<ActivePexInstance*, FunctionInfo> VirtualMachine::FindEventHandler(
  ActivePexInstance* instance, const char* eventName)
{
  for (ActivePexInstance* script = instance; script && script->IsValid();
       script = script->GetParentInstance().get()) {
    auto fn =
      script->GetFunctionByName(eventName, script->GetActiveStateName());
    if (!fn.valid) {
      fn = script->GetFunctionByName(eventName, "");
    }
    if (fn.valid && !fn.IsNative()) {
      return { script, fn };
    }
  }
  return { nullptr, FunctionInfo() };
}

StackIdHolder::StackIdHolder(VirtualMachine& vm_)
  : makeId(vm_.stackIdMaker)
{
  if (!makeId->CreateID(*reinterpret_cast<uint32_t*>(&stackId))) {
    throw std::runtime_error("CreateID failed to create id for stack");
  }
}

StackIdHolder::~StackIdHolder()
{
  bool destroyed = makeId->DestroyID(stackId);
  (void)destroyed;
  assert(destroyed);
}

int32_t StackIdHolder::GetStackId() const
{
  return stackId;
}

StackDepthHolder::StackDepthHolder() = default;

size_t StackDepthHolder::GetStackDepth() const
{
  return depth;
}

void StackDepthHolder::IncreaseStackDepth()
{
  ++depth;
}

void StackDepthHolder::DecreaseStackDepth()
{
  --depth;
}

VarValue VirtualMachine::CallMethod(
  IGameObject* selfObj, const char* methodName,
  std::vector<VarValue>& arguments, std::shared_ptr<StackData> stackData,
  const std::vector<std::shared_ptr<ActivePexInstance>>*
    activePexInstancesOverride,
  const ActivePexInstance* caller)
{
  if (!stackData) {
    stackData.reset(new StackData{ StackIdHolder{ *this } });
  }

  if (!selfObj) {
    return VarValue::None();
  }

  const auto& instances = activePexInstancesOverride
    ? *activePexInstancesOverride
    : selfObj->ListActivePexInstances();

  // TODO: in theory we shouldn't iterate over all scripts, but only use the
  // current one
  for (auto& activeScript : instances) {
    // TODO: const& (ref/optional)
    FunctionInfo functionInfo;

    if (!Utils::stricmp(methodName, "GotoState") ||
        !Utils::stricmp(methodName, "GetState")) {
      functionInfo = activeScript->GetFunctionByName(methodName, "");
    } else {
      functionInfo = activeScript->GetFunctionByName(
        methodName, activeScript->GetActiveStateName());
      if (!functionInfo.valid)
        functionInfo = activeScript->GetFunctionByName(methodName, "");
    }

    if (functionInfo.valid) {
      return activeScript->StartFunction(functionInfo, arguments, stackData);
    }
  }

  // THORNSWOOD (Thornswood #8191). A function a script inherits is in the
  // script it extends, not in its own pex: ReferenceAlias's
  // GetActorReference, Quest's GetStage and the like are Papyrus written
  // in the game's own base scripts. The search above looked only at each
  // attached script's own pex, so a call such as an alias script's
  // GetActorReference() fell through to the natives and was "Method not
  // found". The scripts each attached script extends are searched next,
  // nearest first, for a function written in Papyrus. A function they
  // declare native, or one the server implements natively for that very
  // script (Actor.AddToFaction is Papyrus in the game's Actor.pex and the
  // server's own native), is left to the natives below.
  for (auto& activeScript : instances) {
    for (auto parent = activeScript->GetParentInstance();
         parent && parent->IsValid(); parent = parent->GetParentInstance()) {
      auto natives =
        nativeFunctions.find(CIString(parent->GetSourcePexName().data()));
      if (natives != nativeFunctions.end()) {
        auto native = natives->second.find(CIString(methodName));
        if (native != natives->second.end() && native->second) {
          break;
        }
      }
      FunctionInfo functionInfo =
        parent->GetFunctionByName(methodName, parent->GetActiveStateName());
      if (!functionInfo.valid) {
        functionInfo = parent->GetFunctionByName(methodName, "");
      }
      if (functionInfo.valid && !functionInfo.IsNative()) {
        return parent->StartFunction(functionInfo, arguments, stackData);
      }
    }
  }

  // natives have to be after non-natives (Bethesda overrides native functions
  // in some scripts)
  const char* nativeClass = selfObj->GetParentNativeScript();
  const char* base = nativeClass;
  while (1) {
    if (auto f = nativeFunctions[base][methodName]) {
      auto self = VarValue(selfObj);
      self.SetMetaStackIdHolder(stackData->stackIdHolder);
      try {
        return f(self, arguments);
      } catch (std::exception& e) {
        std::string methodNameFull;
        methodNameFull += base;
        methodNameFull += (base[0] ? "." : "") + std::string(methodName) + "'";
        spdlog::error("VirtualMachine::CallMethod - Native {} errored with {}",
                      methodNameFull, e.what());
        return VarValue::None();
      } catch (...) {
        std::string methodNameFull;
        methodNameFull += base;
        methodNameFull += (base[0] ? "." : "") + std::string(methodName) + "'";
        spdlog::critical(
          "VirtualMachine::CallMethod - Native {} errored with unknown error",
          methodNameFull);
        std::terminate();
        return VarValue::None();
      }
    }
    auto it = allLoadedScripts.find(base);
    if (it == allLoadedScripts.end())
      break;
    base = it->second.fn()->objectTable[0].parentClassName.data();
    if (!base[0])
      break;
  }

  std::string e = "Method not found - '";
  // THORNSWOOD (Thornswood #8190). The final parent can be empty.
  // Keep Scene.Start distinct from Quest.Start after walking the parents.
  e += nativeClass;
  e += (nativeClass[0] ? "." : "") + std::string(methodName) + "'";
  // The script whose code made the call. None when the server itself did.
  if (caller) {
    e += ", called by " + caller->GetSourcePexName();
  }

  spdlog::error("VirtualMachine::CallMethod - {}", e);

  return VarValue::None();
}

std::optional<VarValue> VirtualMachine::GetNativeProperty(
  IGameObject* selfObj, const std::string& propertyName,
  const std::shared_ptr<StackData>& stackData)
{
  if (!selfObj) {
    return std::nullopt;
  }
  const auto getter = "get " + propertyName;
  for (CIString className(selfObj->GetParentNativeScript());
       !className.empty(); className = GetBaseClass(className)) {
    const auto fn =
      GetFunctionImplementation(className, CIString(getter.data()), false);
    if (!fn) {
      continue;
    }
    auto self = VarValue(selfObj);
    if (stackData) {
      self.SetMetaStackIdHolder(stackData->stackIdHolder);
    }
    try {
      return fn(self, {});
    } catch (std::exception& e) {
      spdlog::error("VirtualMachine::GetNativeProperty - {} errored with {}",
                    propertyName, e.what());
      return VarValue::None();
    }
  }
  return std::nullopt;
}

VarValue VirtualMachine::CallStatic(const std::string& className,
                                    const std::string& functionName,
                                    std::vector<VarValue>& arguments,
                                    std::shared_ptr<StackData> stackData)
{
  if (!stackData) {
    stackData.reset(new StackData{ StackIdHolder{ *this } });
  }

  VarValue result = VarValue::None();

  auto f = nativeStaticFunctions[className.data()][functionName.data()]
    ? nativeStaticFunctions[className.data()][functionName.data()]
    : nativeStaticFunctions[""][functionName.data()];

  if (f) {
    auto self = VarValue::None();
    self.SetMetaStackIdHolder(stackData->stackIdHolder);
    try {
      return f(self, arguments);
    } catch (std::exception& e) {
      std::string functionNameFull = className + "." + functionName;
      spdlog::error("VirtualMachine::CallStatic - Native {} errored with {}",
                    functionNameFull, e.what());
      return VarValue::None();
    } catch (...) {
      std::string functionNameFull = className + "." + functionName;
      spdlog::critical(
        "VirtualMachine::CallStatic - Native {} errored with unknown error",
        functionNameFull);
      std::terminate();
      return VarValue::None();
    }
  }

  auto instance = GetInstanceForStaticCalls(className, functionName);
  if (!instance) {
    return VarValue::None();
  }

  // TODO: const&
  FunctionInfo function;
  function = instance->GetFunctionByName(functionName.c_str(), "");

  if (function.valid) {
    if (function.IsNative()) {
      spdlog::error("VirtualMachine::CallStatic - Function not found - '{}'",
                    functionName);
      return VarValue::None();
    }

    result = instance->StartFunction(function, arguments, stackData);
  }
  if (!function.valid) {
    spdlog::error("VirtualMachine::CallStatic - Function is not valid - '{}'",
                  functionName);
    return VarValue::None();
  }

  return result;
}

std::shared_ptr<ActivePexInstance> VirtualMachine::GetInstanceForStaticCalls(
  const std::string& className, const std::string& functionName)
{
  auto known = instancesForStaticCalls.find(className);
  if (known != instancesForStaticCalls.end()) {
    return known->second;
  }

  // THORNSWOOD (Thornswood #10103). The mods' scripts call classes that only
  // a plugin of the game brings (PapyrusUtil, JsonUtil), and the script here
  // or the one it extends may be missing. The game writes that in its log,
  // gives the caller None and goes on. This threw instead, and opcodes run
  // in noexcept functions, so one such call ended the server.
  std::shared_ptr<ActivePexInstance> instance;
  std::string whyNot = "no such script";
  try {
    CIString classNameCi{ className.begin(), className.end() };
    auto it = allLoadedScripts.find(classNameCi);
    if (it == allLoadedScripts.end() && missingScriptHandler) {
      if (auto newScript = missingScriptHandler(className)) {
        it = allLoadedScripts.emplace(classNameCi, *newScript).first;
      }
    }
    if (it != allLoadedScripts.end()) {
      instance = std::make_shared<ActivePexInstance>(it->second, nullptr, this,
                                                     VarValue::None(), "");
    }
  } catch (std::exception& e) {
    whyNot = e.what();
  }

  if (!instance) {
    spdlog::error("VirtualMachine::CallStatic - {}.{} gives None, script '{}' "
                  "can't be run: {} (said once per script)",
                  className, functionName, className, whyNot);
  }
  // Kept when there is none too: looking again lists the whole storage.
  instancesForStaticCalls[className] = instance;
  return instance;
}

PexScript::Lazy VirtualMachine::GetPexByName(const std::string& name) const
{
  auto it = allLoadedScripts.find(CIString{ name.begin(), name.end() });
  if (it != allLoadedScripts.end())
    return it->second;
  return PexScript::Lazy();
}

std::shared_ptr<ActivePexInstance> VirtualMachine::CreateActivePexInstance(
  const std::string& pexScriptName, VarValue activeInstanceOwner,
  const std::shared_ptr<IVariablesHolder>& mapForFillProperties,
  const std::string& childrenName)
{

  auto it = allLoadedScripts.find(
    CIString{ pexScriptName.begin(), pexScriptName.end() });
  if (it != allLoadedScripts.end()) {
    return std::make_shared<ActivePexInstance>(
      it->second, mapForFillProperties, this, activeInstanceOwner,
      childrenName);
  }

  static const std::shared_ptr<ActivePexInstance> notValidInstance =
    std::make_shared<ActivePexInstance>();

  if (pexScriptName != "")
    throw std::runtime_error("Unable to find script '" + pexScriptName + "'");

  return notValidInstance;
}

bool VirtualMachine::IsNativeFunctionByNameExisted(
  const std::string& name) const
{
  for (auto& staticFunction : nativeStaticFunctions) {
    if (staticFunction.first == name.data())
      return true;
  }

  for (auto& metod : nativeFunctions) {
    for (auto& func : metod.second)
      if (func.first == name.data())
        return true;
  }

  return false;
}

void VirtualMachine::RemoveObject(const std::shared_ptr<IGameObject>& self)
{
  gameObjectsHolder.erase(self);
}
