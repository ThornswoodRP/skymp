#include "CallNative.h"
#include "CallNativeApi.h"
#include "GetNativeFunctionAddr.h"
#include "NullPointerException.h"
#include "Overloaded.h"
#include "SendAnimationEvent.h"
#include "SkyrimPlatform.h"
#include "StringHolder.h"
#include "VmCall.h"
#include "VmCallback.h"

#include <spdlog/spdlog.h>

extern CallNativeApi::NativeCallRequirements g_nativeCallRequirements;

Variable CallNative::AnySafeToVariable(const CallNative::AnySafe& v,
                                       bool treatNumberAsInt = false)
{
  if (v.valueless_by_exception()) {
    Variable res;
    res.SetNone();
    return res;
  }
  return std::visit(
    Viet::Overloaded{
      [&](double f) {
        Variable res;
        treatNumberAsInt ? res.SetSInt((int)floor(f)) : res.SetFloat((float)f);
        return res;
      },
      [](bool b) {
        Variable res;
        res.SetBool(b);
        return res;
      },
      [](const std::string& s) {
        Variable res;
        res.SetString(StringHolder::ThreadSingleton()[s]);
        return res;
      },
      [](const CallNative::ObjectPtr& obj) {
        Variable res;
        res.SetNone();
        if (!obj) {
          return res;
        }

        bool isNotForm = obj->GetType() == std::string("ActiveMagicEffect") ||
          obj->GetType() == std::string("ColorComponent") ||
          obj->GetType() == std::string("Alias") ||
          obj->GetType() == std::string("ReferenceAlias") ||
          obj->GetType() == std::string("LocationAlias");

        RE::VMTypeID id = 0;

        if (isNotForm) {
          static auto vm = VM::GetSingleton(); // hotpath, optimize with static

          if (!vm) {
            return res;
          }

          bool isValid = vm->GetTypeIDForScriptObject(obj->GetType(), id);

          if (!isValid) {
            return res;
          }
        }

        auto nativePtrRaw =
          reinterpret_cast<RE::TESForm*>(obj->GetNativeObjectPtr());
        if (!nativePtrRaw) {
          throw NullPointerException("nativePtrRaw");
        }

        id = isNotForm
          ? id
          : static_cast<RE::VMTypeID>(nativePtrRaw->formType.get());

        RE::BSScript::PackHandle(&res, nativePtrRaw, id);
        return res;
      },
      [](auto) -> Variable {
        throw std::runtime_error("Unable to cast the argument to Variable");
      } },
    v);
}

namespace {

CallNative::ObjectPtr GetSingleObjectPtr(
  const Variable& r, std::optional<const char*> className = std::nullopt)
{
  using namespace CallNative;
  static auto vmImpl = VM::GetSingleton(); // hotpath, optimize with static
  if (!vmImpl) {
    throw NullPointerException("vmImpl");
  }

  auto object = r.GetObject();
  if (!object) {
    return ObjectPtr();
  }

  auto policy = vmImpl->GetObjectHandlePolicy();

  void* objPtr = nullptr;

  for (int i = 0; i < static_cast<int>(RE::FormType::Max); ++i) {
    if (policy->HandleIsType(i, object->handle)) {
      objPtr = object->Resolve(i);
      break;
    }
  }

  // Thornswood #9073 (upstream SkyMP 2489): aliases and active effects are
  // not forms, and their handles carry VM type ids past the last form type
  // (CommonLibSSE: BGSBaseAlias 139, BGSRefAlias 140, BGSLocAlias 141,
  // ActiveEffect 142), so the loop above never found them and Quest's
  // getNthAlias or getAliasByName gave null. Such an object is named by what
  // it is, since a script attached to it names a class the platform does
  // not have, and a cast to ReferenceAlias from Alias is not possible.
  if (!objPtr) {
    static const std::pair<RE::VMTypeID, const char*> kNotForms[] = {
      { RE::BGSRefAlias::VMTYPEID, "ReferenceAlias" },
      { RE::BGSLocAlias::VMTYPEID, "LocationAlias" },
      { RE::BGSBaseAlias::VMTYPEID, "Alias" },
      { RE::ActiveEffect::VMTYPEID, "ActiveMagicEffect" },
    };
    for (auto& [typeId, typeName] : kNotForms) {
      if (policy->HandleIsType(typeId, object->handle)) {
        if (void* p = object->Resolve(typeId)) {
          return std::make_shared<Object>(typeName, p);
        }
        return ObjectPtr();
      }
    }
  }

  if (objPtr) {
    auto objectTypeInfo = r.varType.GetTypeInfo();
    if (!objectTypeInfo) {
      throw NullPointerException("objectTypeInfo");
    }
    return std::make_shared<Object>(
      className.has_value() ? *className : objectTypeInfo->GetName(), objPtr);
  } else {
    return ObjectPtr();
  }
}

CallNative::AnySafe VariableToAnySafe(
  const Variable& r, std::optional<const char*> className = std::nullopt)
{
  using namespace CallNative;

  switch (r.varType.GetUnmangledRawType()) {
    case TypeInfo::RawType::kNone:
      return ObjectPtr();
    case TypeInfo::RawType::kObject:
      return GetSingleObjectPtr(r, className);
    case TypeInfo::RawType::kString:
      return (std::string)r.GetString().data();
    case TypeInfo::RawType::kInt:
      return (double)r.GetSInt();
    case TypeInfo::RawType::kFloat:
      return (double)r.GetFloat();
    case TypeInfo::RawType::kBool:
      return r.GetBool();
    case TypeInfo::RawType::kNoneArray:
      throw std::runtime_error(
        "Functions with NoneArray return type are not supported");
    case TypeInfo::RawType::kObjectArray: {
      // Thornswood #9073 (upstream SkyMP 2489): a None array is an empty
      // one, and each element is named by the array's element type, as a
      // single return value is named by the function's return type.
      auto array = r.GetArray();
      std::vector<CallNative::ObjectPtr> out{};
      if (!array) {
        return out;
      }
      out.reserve(array->size());
      for (const auto& item : *array) {
        out.push_back(GetSingleObjectPtr(item, className));
      }
      return out;
    }
    case TypeInfo::RawType::kStringArray: {
      auto array = r.GetArray();
      std::vector<std::string> out{};
      if (!array) {
        return out;
      }
      out.reserve(array->size());
      for (const auto& item : *array) {
        out.push_back(item.GetString().data());
      }
      return out;
    }
    case TypeInfo::RawType::kIntArray: {
      auto array = r.GetArray();
      std::vector<double> out{};
      if (!array) {
        return out;
      }
      out.reserve(array->size());
      for (int i = 0; i < array->size(); ++i) {
        out.push_back(static_cast<double>((*array)[i].GetSInt()));
      }
      return out;
    }
    case TypeInfo::RawType::kFloatArray: {
      auto array = r.GetArray();
      std::vector<double> out{};
      if (!array) {
        return out;
      }
      out.reserve(array->size());
      for (int i = 0; i < array->size(); ++i) {
        out.push_back(static_cast<double>((*array)[i].GetFloat()));
      }
      return out;
    }
    case TypeInfo::RawType::kBoolArray: {
      auto array = r.GetArray();
      std::vector<bool> out{};
      if (!array) {
        return out;
      }
      out.reserve(array->size());
      for (const auto& item : *array) {
        out.push_back(item.GetBool());
      }
      return out;
    }
    default:
      throw std::runtime_error("Unknown function return type");
  }
}

// Thornswood #9073 (upstream SkyMP 449): a native's parameter that is an
// array. A JavaScript array came here as a vector and was refused ("Unable to
// cast the argument to Variable"), so no native that takes an array could be
// called. It becomes a Papyrus array of the parameter's own element type,
// made by the VM, each element converted as a single argument is. None for
// an array parameter is a None array, as in Papyrus.
std::vector<CallNative::AnySafe> ArrayElements(const CallNative::AnySafe& v)
{
  using namespace CallNative;
  return std::visit(
    Viet::Overloaded{
      [](const std::vector<double>& a) {
        return std::vector<AnySafe>(a.begin(), a.end());
      },
      [](const std::vector<std::string>& a) {
        return std::vector<AnySafe>(a.begin(), a.end());
      },
      [](const std::vector<bool>& a) {
        std::vector<AnySafe> out;
        out.reserve(a.size());
        for (bool b : a) {
          out.push_back(b);
        }
        return out;
      },
      [](const std::vector<ObjectPtr>& a) {
        return std::vector<AnySafe>(a.begin(), a.end());
      },
      [](auto&&) -> std::vector<AnySafe> {
        throw std::runtime_error("Expected an array for an array parameter");
      } },
    v);
}

Variable ArgumentToVariable(const CallNative::AnySafe& v,
                            const TypeInfo& paramType)
{
  using namespace CallNative;

  if (!paramType.IsArray()) {
    return AnySafeToVariable(v, paramType.IsInt());
  }

  if (std::holds_alternative<ObjectPtr>(v)) {
    if (std::get<ObjectPtr>(v)) {
      throw std::runtime_error("Expected an array for an array parameter");
    }
    Variable none;
    none.SetNone();
    return none;
  }

  std::vector<AnySafe> elements = ArrayElements(v);

  TypeInfo::RawType elementType;
  size_t expectedIndex;
  switch (paramType.GetUnmangledRawType()) {
    case TypeInfo::RawType::kIntArray:
      elementType = TypeInfo::RawType::kInt;
      expectedIndex = GetIndexFor<double>();
      break;
    case TypeInfo::RawType::kFloatArray:
      elementType = TypeInfo::RawType::kFloat;
      expectedIndex = GetIndexFor<double>();
      break;
    case TypeInfo::RawType::kStringArray:
      elementType = TypeInfo::RawType::kString;
      expectedIndex = GetIndexFor<std::string>();
      break;
    case TypeInfo::RawType::kBoolArray:
      elementType = TypeInfo::RawType::kBool;
      expectedIndex = GetIndexFor<bool>();
      break;
    case TypeInfo::RawType::kObjectArray:
      elementType = TypeInfo::RawType::kObject;
      expectedIndex = GetIndexFor<ObjectPtr>();
      break;
    default:
      throw std::runtime_error("Arrays of this parameter type are not "
                               "supported");
  }

  for (size_t i = 0; i < elements.size(); ++i) {
    if (elements[i].index() != expectedIndex) {
      throw std::runtime_error("Array element " + std::to_string(i) +
                               " does not match the parameter's type");
    }
  }

  static auto vm = VM::GetSingleton(); // hotpath, optimize with static
  if (!vm) {
    throw NullPointerException("vm");
  }

  RE::BSTSmartPointer<RE::BSScript::Array> array;
  const auto size = static_cast<uint32_t>(elements.size());
  bool created = false;
  if (elementType == TypeInfo::RawType::kObject) {
    auto elementInfo = paramType.GetTypeInfo();
    if (!elementInfo) {
      throw NullPointerException("elementInfo");
    }
    created = vm->CreateArray(elementType,
                              RE::BSFixedString(elementInfo->GetName()), size,
                              array);
  } else {
    created = vm->CreateArray(TypeInfo(elementType), size, array);
  }
  if (!created || !array) {
    throw std::runtime_error("The VM could not make the array argument");
  }

  for (uint32_t i = 0; i < size; ++i) {
    (*array)[i] = AnySafeToVariable(elements[i],
                                    elementType == TypeInfo::RawType::kInt);
  }

  Variable res;
  res.SetArray(std::move(array));
  return res;
}

bool IsActorOrObjectRefr(const std::string& className)
{
  return !stricmp(className.data(), "Actor") ||
    !stricmp(className.data(), "ObjectReference");
}

bool IsActorOrObjectRefr(RE::FormType formType)
{
  return formType == RE::FormType::ActorCharacter ||
    formType == RE::FormType::Reference;
}

bool IsAddItem(const std::string& className, const std::string& classFunc,
               RE::TESForm* rawSelf)
{
  return IsActorOrObjectRefr(className) &&
    !stricmp(classFunc.data(), "addItem") && rawSelf &&
    IsActorOrObjectRefr(rawSelf->formType.get());
}

bool IsRemoveItem(const std::string& className, const std::string& classFunc,
                  RE::TESForm* rawSelf)
{
  return IsActorOrObjectRefr(className) &&
    !stricmp(classFunc.data(), "removeItem") && rawSelf &&
    IsActorOrObjectRefr(rawSelf->formType.get());
}

// Thornswood #9073 (upstream SkyMP 563): the items an addItem or removeItem
// call moves. Papyrus's AddItem and RemoveItem take a form list as well as an
// item and move aiCount of every item in it: the game's handlers (SkyrimSE
// 1.6.1170 ids 22000 and 22001) walk the list's own forms, once, and take
// each that is a bound object (TESForm vfunc 0x27, IsBoundObject); a nested
// list and the forms a script added are skipped. These two calls never reach
// those handlers, so a form list moved nothing, and any form that was not an
// item was used as one.
template <class F>
void ForEachContainerItem(const CallNative::ObjectPtr& obj, F&& f)
{
  auto form =
    obj ? reinterpret_cast<RE::TESForm*>(obj->GetNativeObjectPtr()) : nullptr;
  if (!form) {
    return;
  }
  if (auto list = form->As<RE::BGSListForm>()) {
    for (RE::TESForm* item : list->forms) {
      if (item && item->IsBoundObject()) {
        f(static_cast<RE::TESBoundObject*>(item));
      }
    }
    return;
  }
  if (form->IsBoundObject()) {
    f(static_cast<RE::TESBoundObject*>(form));
  }
}
}

CallNative::AnySafe CallNative::CallNativeSafe(Arguments& args_)
{
  // TEMPORARY Thornswood #10724: where a plugin's call into the game goes
  const auto callBegan = NativeCallNow();
  // END TEMPORARY Thornswood #10724
  auto& [vm, stackId, className, classFunc, self, args, numArgs, provider,
         gameThrQ, jsThrQ, latentCallback] = args_;

  auto funcInfo = provider.GetFunctionInfo(className, classFunc);

  if (!funcInfo) {
    vm->ReloadType(className.data());
    funcInfo = provider.GetFunctionInfo(className, classFunc);
  }

  if (!funcInfo) {
    throw std::runtime_error("Native function not found '" +
                             std::string(className) + "." +
                             std::string(classFunc) + "' ");
  }

  if (!funcInfo->IsNative()) {
    throw std::runtime_error("Function is not native '" +
                             std::string(className) + "." +
                             std::string(classFunc) + "' ");
  }

  RE::TESForm* rawSelf = nullptr;
  if (!funcInfo->IsGlobal()) {
    if (self)
      rawSelf = (RE::TESForm*)self->GetNativeObjectPtr();
  }

  if (rawSelf && funcInfo->IsGlobal()) {
    throw std::runtime_error("Expected self to be null ('" +
                             std::string(className) + "." +
                             std::string(classFunc) + "' is Global function)");
  }
  if (!rawSelf && !funcInfo->IsGlobal()) {
    throw std::runtime_error("Expected self to be non-null ('" +
                             std::string(className) + "." +
                             std::string(classFunc) + "' is Member function)");
  }

  if (numArgs > g_maxArgs)
    throw std::runtime_error("Too many arguments passed (" +
                             std::to_string(numArgs) + "), the limit is " +
                             std::to_string(g_maxArgs));

  if (funcInfo->GetParamCount() != numArgs) {
    std::stringstream ss;
    ss << "Function requires " << funcInfo->GetParamCount()
       << " arguments, but " << numArgs << " passed";
    throw std::runtime_error(ss.str());
  }

  auto f = funcInfo->GetIFunction();
  static auto vmImpl = VM::GetSingleton(); // hotpath, optimize with static
  if (!vmImpl)
    throw NullPointerException("vmImpl");

  auto stackIterator = vmImpl->allRunningStacks.find(stackId);
  if (stackIterator == vmImpl->allRunningStacks.end())
    throw std::runtime_error("Bad stackIterator");

  auto it = vmImpl->objectTypeMap.find(f->GetObjectTypeName());
  if (it == vmImpl->objectTypeMap.end())
    throw std::runtime_error("Unable to find owning object type");

  stackIterator->second->top->owningFunction = f;
  stackIterator->second->top->owningObjectType = it->second;
  stackIterator->second->top->self = AnySafeToVariable(self);
  stackIterator->second->top->size = numArgs;

  bool isSendAnimEvent = (!stricmp(className.data(), "Debug") &&
                          !stricmp(classFunc.data(), "sendAnimationEvent"));
  if (isSendAnimEvent) {
    std::vector<AnySafe> _args;
    for (auto it = args; it < args + numArgs; it++)
      _args.push_back(*it);
    gameThrQ.AddTask([=](Viet::Void) { SendAnimationEvent::Run(_args); });
    return ObjectPtr();
  }

  bool isClearDestruction = (!stricmp(className.data(), "ObjectReference") &&
                             !stricmp(classFunc.data(), "ClearDestruction"));
  if (isClearDestruction) {
    if (!rawSelf)
      return ObjectPtr();

    auto formId = rawSelf->GetFormID();

    gameThrQ.AddTask([formId](Viet::Void) {
      if (auto refr = RE::TESForm::LookupByID<RE::TESObjectREFR>(formId)) {
        if (refr->GetFormID() == formId &&
            refr->GetFormType() == RE::FormType::Reference) {
          // change name
          Offsets::Unknown(nullptr, nullptr, refr);
        }
      }
    });
    return ObjectPtr();
  }

  bool isQueueNiNodeUpdate = !stricmp(classFunc.data(), "queueNiNodeUpdate");
  if (isQueueNiNodeUpdate) {
    CallNative::ObjectPtr _self = self;
    gameThrQ.AddTask([_self](Viet::Void) {
      auto nativeActorPtr = (RE::Actor*)_self->GetNativeObjectPtr();
      if (!nativeActorPtr)
        throw NullPointerException("nativeActorPtr");
      if (nativeActorPtr->formType.get() != RE::FormType::ActorCharacter)
        throw std::runtime_error("QueueNiNodeUpdate must be called on Actor");
      // this is called QueueNiNodeUpdate in skse
      nativeActorPtr->DoReset3D(false);
    });
    return ObjectPtr();
  }

  if (!stricmp(classFunc.data(), "pushActorAway")) {
    auto targetActor = std::get<ObjectPtr>(args_.args[0]);
    if (!targetActor)
      throw NullPointerException("targetActor");

    auto nativeTargetActor = (RE::Actor*)targetActor->GetNativeObjectPtr();
    if (!nativeTargetActor)
      throw NullPointerException("nativeTargetActor");

    if (nativeTargetActor->formType != RE::FormType::ActorCharacter)
      throw std::runtime_error(
        "nativeTargetActor - unexpected formType (" +
        std::to_string(static_cast<int>(nativeTargetActor->formType.get())) +
        ")");

    const auto targetActorId = nativeTargetActor->formID;
    const auto mag = static_cast<float>(std::get<double>(args_.args[1]));

    gameThrQ.AddTask([mag, nativeTargetActor, targetActorId](Viet::Void) {
      if (RE::TESForm::LookupByID<RE::Actor>(targetActorId) !=
          nativeTargetActor)
        return;
      if (!g_nativeCallRequirements.vm)
        throw NullPointerException("g_nativeCallRequirements.vm");

      Offsets::PushActorAway(g_nativeCallRequirements.vm,
                             g_nativeCallRequirements.stackId,
                             nativeTargetActor, nativeTargetActor, mag);
    });
    return ObjectPtr();
  }

  if (!stricmp(classFunc.data(), "getFormID"))
    return (double)rawSelf->formID;

  if (!stricmp(className.data(), "Game") &&
      !stricmp(classFunc.data(), "getFormEx")) {
    auto form =
      RE::TESForm::LookupByID((uint32_t)std::get<double>(args_.args[0]));
    return form ? std::make_shared<Object>("Form", form) : ObjectPtr();
  }

  if (IsAddItem(className, classFunc, rawSelf)) {

    if (auto refr = reinterpret_cast<RE::TESObjectREFR*>(rawSelf)) {

      auto obj = std::get<CallNative::ObjectPtr>(args_.args[0]);
      int32_t count = std::get<double>(args_.args[1]);

      ForEachContainerItem(
        obj, [&](RE::TESBoundObject* boundObject) {
          refr->AddObjectToContainer(boundObject, nullptr, count, nullptr);
        });
    }
    return ObjectPtr();
  }

  if (IsRemoveItem(className, classFunc, rawSelf)) {

    if (auto refr = reinterpret_cast<RE::TESObjectREFR*>(rawSelf)) {

      auto obj = std::get<CallNative::ObjectPtr>(args_.args[0]);
      int32_t count = std::get<double>(args_.args[1]);
      auto objToMove = std::get<CallNative::ObjectPtr>(args_.args[3]);

      RE::TESObjectREFR* refrToMove = objToMove
        ? reinterpret_cast<RE::TESObjectREFR*>(objToMove->GetNativeObjectPtr())
        : nullptr;

      if (count < 0)
        count = std::numeric_limits<int32_t>::max();

      ForEachContainerItem(
        obj, [&](RE::TESBoundObject* boundObject) {
          refr->RemoveItem(boundObject, count,
                           RE::ITEM_REMOVE_REASON::kRemove, nullptr,
                           refrToMove);
        });
    }
    return ObjectPtr();
  }

  auto topArgs = stackIterator->second->top->args;
  for (int i = 0; i < numArgs; i++) {
    FixedString unusedNameOut;
    TypeInfo typeOut;
    f->GetParam(i, unusedNameOut, typeOut);

    topArgs[i] = ArgumentToVariable(args[i], typeOut);
  }

  if (funcInfo->IsLatent()) {
    VmFunctionArguments vmFuncArgs(
      [](void* numArgs) { return (size_t)numArgs; },
      [&args_, &f](size_t i) {
        FixedString unusedNameOut;
        TypeInfo typeOut;
        f->GetParam(i, unusedNameOut, typeOut);
        return ArgumentToVariable(args_.args[i], typeOut);
      },
      (void*)numArgs);
    auto fsClassName = AnySafeToVariable(className).GetString();
    auto fsClassFunc = AnySafeToVariable(classFunc).GetString();
    auto selfScriptObject = rawSelf
      ? AnySafeToVariable(self).value.obj
      : RE::BSTSmartPointer<RE::BSScript::Object>();

    auto funcReturnType = funcInfo->GetReturnType().className;
    auto jsThrQPtr = &jsThrQ;
    auto cb = latentCallback;
    auto onResult = [cb, funcReturnType, jsThrQPtr](const Variable& result) {
      // Trace, not info (Thornswood #1031): one line for every latent native
      // call, 1,324 in six minutes of a dev session on 28 September, flushed
      // on the game's thread, and it names nothing.
      spdlog::trace("onResult called");
      jsThrQPtr->AddTask([=](Napi::Env env) {
        if (!cb)
          throw NullPointerException("cb");
        cb(env, VariableToAnySafe(result, funcReturnType));
      });
    };
    VmCall::Run(*vmImpl, fsClassName, fsClassFunc, &selfScriptObject,
                vmFuncArgs, onResult, nullptr);
    return ObjectPtr();
  }

  RE::BSScript::IFunction::CallResult callResult =
    RE::BSScript::IFunction::CallResult::kFailedAbort;
  SkyrimPlatform::GetSingleton()->PushToWorkerAndWait(
    f, stackIterator->second, vmImpl->GetErrorLogger(), vmImpl, &callResult);
  if (callResult != RE::BSScript::IFunction::CallResult::kCompleted) {
    throw std::runtime_error("Bad call result " +
                             std::to_string((int)callResult));
  }

  auto& r = stackIterator->second->returnValue;

  // TEMPORARY Thornswood #10724: where a plugin's call into the game goes
  auto answer = VariableToAnySafe(r, funcInfo->GetReturnType().className);
  static NativeCallTimes times;
  auto& marks = SkyrimPlatform::GetSingleton()->CallMarks();
  marks.begin = callBegan;
  marks.end = NativeCallNow();
  times.Add(className, classFunc, marks);
  if (const auto line = times.Line(marks.end); !line.empty()) {
    spdlog::info("{}", line);
  }
  return answer;
  // END TEMPORARY Thornswood #10724
}

namespace {
bool IsInstanceOf(
  RE::BSTSmartPointer<RE::BSScript::ObjectTypeInfo>& objectInfo,
  const char* parentType)
{
  RE::BSScript::ObjectTypeInfo* objectInQuestion = objectInfo.get();

  if (!objectInQuestion)
    throw NullPointerException("objectInQuestion");

  while (true) {

    if (!stricmp(objectInQuestion->GetName(), parentType))
      return true;

    objectInQuestion = objectInQuestion->GetParent();

    if (!objectInQuestion)
      return false;
  }
};

void GetScriptObjectType(
  VM& vm, RE::VMTypeID vmTypeID,
  RE::BSTSmartPointer<RE::BSScript::ObjectTypeInfo>& objectTypeInfo)
{
  bool res = vm.GetScriptObjectType(vmTypeID, objectTypeInfo);

  if (!objectTypeInfo)
    throw NullPointerException("objectTypeInfo");

  if (!res)
    throw std::runtime_error("GetScriptObjectType returned false");
};

}

// I don't think this implementation covers all cases but it should work
// for TESForm and derived classes
CallNative::AnySafe CallNative::DynamicCast(const std::string& outputTypeName,
                                            const AnySafe& from_)
{
  static const auto objectIndex = AnySafe(ObjectPtr()).index();
  if (from_.index() != objectIndex)
    throw std::runtime_error("Dynamic cast can only cast objects");

  auto& fromObjPtr = std::get<ObjectPtr>(from_);
  if (!fromObjPtr)
    return ObjectPtr(); // DynamicCast should return None for None argument

  auto rawPtr = fromObjPtr->GetNativeObjectPtr();
  if (!rawPtr)
    throw NullPointerException("rawPtr");

  if (!stricmp(fromObjPtr->GetType(), outputTypeName.data()))
    return from_;

  static auto vm = VM::GetSingleton(); // hotpath, optimize with static
  if (!vm)
    throw NullPointerException("vm");

  RE::VMTypeID fromTypeId;
  RE::VMTypeID outputTypeId;

  if (!vm->GetTypeIDForScriptObject(fromObjPtr->GetType(), fromTypeId))
    return ObjectPtr();

  if (!vm->GetTypeIDForScriptObject(outputTypeName.data(), outputTypeId))
    return ObjectPtr();

  RE::BSTSmartPointer<RE::BSScript::ObjectTypeInfo> fromTypeInfoPtr;
  RE::BSTSmartPointer<RE::BSScript::ObjectTypeInfo> outTypeInfoPtr;

  GetScriptObjectType(*vm, fromTypeId, fromTypeInfoPtr);
  GetScriptObjectType(*vm, outputTypeId, outTypeInfoPtr);

  if (IsInstanceOf(fromTypeInfoPtr, "Form")) {

    auto form = (RE::TESForm*)rawPtr;

    RE::BSTSmartPointer<RE::BSScript::ObjectTypeInfo> objInfoFormType;
    RE::VMTypeID formTypeId = (RE::VMTypeID)form->formType.get();
    GetScriptObjectType(*vm, formTypeId, objInfoFormType);

    const bool IsParentOf =
      IsInstanceOf(outTypeInfoPtr, fromTypeInfoPtr->GetName());
    const bool IsChildOf =
      IsInstanceOf(fromTypeInfoPtr, outTypeInfoPtr->GetName());

    const bool IsFormHasNeedParent =
      IsInstanceOf(objInfoFormType, outputTypeName.data());

    if (IsChildOf || IsParentOf && IsFormHasNeedParent) {

      return std::shared_ptr<Object>(
        new Object(outTypeInfoPtr->GetName(), form));
    }
  }

  return ObjectPtr();
}

CallNative::AnySafe CallNative::ScriptValueToAnySafe(const Variable& v)
{
  return ::VariableToAnySafe(v);
}
