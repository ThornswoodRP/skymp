#include "VmProvider.h"
#include "GetNativeFunctionAddr.h"
#include "NullPointerException.h"
#include <optional>

namespace {
const RE::BSTSmartPointer<RE::BSScript::ObjectTypeInfo>& FindType(
  const std::string& className)
{
  auto vm = VM::GetSingleton();
  if (!vm)
    throw NullPointerException("vm");

  // Thornswood #7763. The first tick resolves every bound function.
  // Intern the class name once and use the VM's own index on both sides
  // of a reload. Match the text if the pool has no matching key, including
  // a default empty string and a separately interned empty name.
  const FixedString key(className.c_str());
  for (int i = 0; i < 2; ++i) {
    auto found = vm->objectTypeMap.find(key);
    if (found != vm->objectTypeMap.end())
      return found->second;
    for (auto& [thisClassName, classInfo] : vm->objectTypeMap) {
      if (!stricmp(thisClassName.data(), className.data()))
        return classInfo;
    }
    if (!vm->ReloadType(className.data()))
      break;
  }

  static const RE::BSTSmartPointer<RE::BSScript::ObjectTypeInfo> notFound;
  return notFound;
}

struct AdditionalFunctionInfo
{
  enum class Type
  {
    Invalid = -1,
    Global,
    Member
  };
  Type type = Type::Invalid;

  std::vector<TypeInfo> paramTypes;
};

using FunctionFindResult =
  std::pair<RE::BSTSmartPointer<RE::BSScript::IFunction>,
            AdditionalFunctionInfo>;

struct FindFunctionCache
{
  std::unordered_map<
    std::string,
    std::unordered_map<std::string, std::unique_ptr<FunctionInfo_>>>
    funcByFullName;
};

FunctionFindResult FindFunction(const RE::BSScript::ObjectTypeInfo* classInfo,
                                const std::string& funcName)
{
  FunctionFindResult res;

  for (uint32_t i = 0; i < classInfo->GetNumGlobalFuncs(); ++i) {
    auto& f = classInfo->GetGlobalFuncIter()[i].func;
    if (f && !stricmp(f->GetName().data(), funcName.data())) {
      res.first = f;
      res.second.type = AdditionalFunctionInfo::Type::Global;
      break;
    }
  }
  for (uint32_t i = 0; i < classInfo->GetNumMemberFuncs(); ++i) {
    auto& f = classInfo->GetMemberFuncIter()[i].func;
    if (f && !stricmp(f->GetName().data(), funcName.data())) {
      res.first = f;
      res.second.type = AdditionalFunctionInfo::Type::Member;
      break;
    }
  }

  if (res.first) {
    FixedString outNameDummy;
    auto n = res.first->GetParamCount();
    res.second.paramTypes.resize(n);
    for (uint32_t i = 0; i < n; ++i)
      res.first->GetParam(i, outNameDummy, res.second.paramTypes[i]);
  }

  return res;
}

class VmFunctionInfo : public FunctionInfo_
{
public:
  VmFunctionInfo(const FunctionFindResult& r_)
    : f(r_.first)
    , info(r_.second)
  {
  }

  size_t GetParamCount() override { return info.paramTypes.size(); }

  ValueType GetReturnType() override
  {
    return MakeValueType(f->GetReturnType());
  }

  bool IsGlobal() override
  {
    switch (info.type) {
      case AdditionalFunctionInfo::Type::Global:
        return true;
      case AdditionalFunctionInfo::Type::Member:
        return false;
      default:
        throw std::runtime_error("Invalid function type");
    }
  }

  bool IsLatent() override { return GetResult().isLatent; }

  bool IsNative() override { return GetResult().isNative; }

  RE::BSTSmartPointer<RE::BSScript::IFunction> GetIFunction() override
  {
    return f;
  }

  bool UsesLongSignature() override { return GetResult().useLongSignature; }

  ValueType GetParamType(size_t i) override
  {
    if (i >= info.paramTypes.size())
      throw std::runtime_error("GetParamType: Bad index (" +
                               std::to_string(i) + "), size was (" +
                               std::to_string(info.paramTypes.size()) + ")");
    return MakeValueType(info.paramTypes[i]);
  }

private:
  std::optional<GetNativeFunctionAddr::Result> result;
  RE::BSTSmartPointer<RE::BSScript::IFunction> f;
  AdditionalFunctionInfo info;

  static ValueType MakeValueType(TypeInfo typeInfo)
  {
    ValueType res;
    res.type = typeInfo.GetUnmangledRawType();
    // Thornswood #9073 (upstream SkyMP 2489): an object array is named by its
    // element type, so its elements get a class as a single object does.
    if (res.type == TypeInfo::RawType::kObject ||
        res.type == TypeInfo::RawType::kObjectArray) {
      auto objTypeInfo = typeInfo.GetTypeInfo();
      if (!objTypeInfo)
        throw NullPointerException("objTypeInfo");
      res.className = objTypeInfo->GetName();
    }
    return res;
  }

  const GetNativeFunctionAddr::Result& GetResult()
  {
    if (!result) {
      result = GetNativeFunctionAddr::Run(*f);
    }
    return *result;
  }
};

const std::unique_ptr<FunctionInfo_>& FindFunction(
  FindFunctionCache& cache, const std::string& className,
  const std::string& funcName)
{
  auto& f = cache.funcByFullName[className][funcName];
  if (!f) {
    auto& classInfo = FindType(className);
    if (!classInfo)
      throw std::runtime_error("'" + std::string(className) +
                               "' is not a valid Papyrus class name");

    RE::BSScript::ObjectTypeInfo* p = classInfo.get();
    while (p) {
      auto findRes = FindFunction(p, funcName);
      if (findRes.first) {
        f.reset(new VmFunctionInfo(findRes));
        break;
      }
      p = p->GetParent();
    }
  }
  return f;
}

bool IsDerivedFrom(const RE::BSScript::ObjectTypeInfo& obj,
                   const RE::BSScript::ObjectTypeInfo& requestedParamType)
{
  auto p = &obj;
  while (p) {
    if (!stricmp(p->GetName(), requestedParamType.GetName()))
      return true;
    p = obj.GetParent();
  }
  return false;
}
}

struct VmProvider::Impl
{
  std::unordered_map<std::string, std::optional<bool>> isDerivedFromCache;
  FindFunctionCache findFunctionCache;
};

VmProvider& VmProvider::GetSingleton()
{
  static VmProvider g_instance;
  return g_instance;
}

FunctionInfo_* VmProvider::GetFunctionInfo(const std::string& className,
                                           const std::string& funcName)
{
  return ::FindFunction(pImpl->findFunctionCache, className, funcName).get();
}

bool VmProvider::IsDerivedFrom(const char* derivedClassName,
                               const char* baseClassName)
{
  char buf[1024] = { 0 };
  sprintf_s(buf, "%s.%s", derivedClassName, baseClassName);
  auto& v = pImpl->isDerivedFromCache[buf];
  if (!v.has_value()) {
    auto derived = FindType(derivedClassName);
    auto base = FindType(baseClassName);
    v = derived && base && ::IsDerivedFrom(*derived, *base);
  }
  return *v;
}

VmProvider::VmProvider()
  : pImpl(new Impl)
{
}
