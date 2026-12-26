#include "PapyrusLeveledBase.h"

#include "WorldState.h"
#include "libespm/espm.h"
#include "script_objects/EspmGameObject.h"
#include <algorithm>

namespace {
const espm::LeveledListBase* ToLeveledList(const espm::LookupResult& res)
{
  if (!res.rec) {
    return nullptr;
  }
  auto type = res.rec->GetType();
  if (type == espm::LVLI::kType || type == espm::LVLN::kType ||
      type == "LVSP") {
    return reinterpret_cast<const espm::LeveledListBase*>(res.rec);
  }
  return nullptr;
}
}

WorldState* PapyrusLeveledBase::GetWorldState() const
{
  return compatibilityPolicy ? compatibilityPolicy->GetWorldState() : nullptr;
}

std::vector<uint32_t> PapyrusLeveledBase::GetFormIds(
  const espm::LookupResult& list) const
{
  std::vector<uint32_t> result;
  auto leveledList = ToLeveledList(list);
  if (!leveledList) {
    return result;
  }

  espm::CompressedFieldsCache dummyCache;
  auto data = leveledList->GetData(dummyCache);
  for (size_t i = 0; i < data.numEntries; ++i) {
    result.push_back(list.ToGlobalId(data.entries[i].formId));
  }

  if (auto worldState = GetWorldState()) {
    auto listId = list.ToGlobalId(list.rec->GetId());
    if (auto added = worldState->scriptAddedForms.GetLeveledList(listId)) {
      for (auto& entry : *added) {
        result.push_back(entry.formId);
      }
    }
  }
  return result;
}

VarValue PapyrusLeveledBase::GetNumForms(
  VarValue self, const std::vector<VarValue>& arguments)
{
  return VarValue(static_cast<int>(GetFormIds(GetRecordPtr(self)).size()));
}

VarValue PapyrusLeveledBase::GetNthForm(VarValue self,
                                        const std::vector<VarValue>& arguments)
{
  if (arguments.size() < 1) {
    throw std::runtime_error(strName +
                             ".GetNthForm requires at least 1 argument");
  }

  const auto& list = GetRecordPtr(self);
  if (!list.rec) {
    throw std::runtime_error("Self not found");
  }

  auto formIds = GetFormIds(list);
  int index = static_cast<int>(arguments[0]);
  if (index >= 0 && static_cast<int>(formIds.size()) > index) {
    auto lookupRes = list.parent->LookupById(formIds[index]);
    if (lookupRes.rec) {
      return VarValue(std::make_shared<EspmGameObject>(lookupRes));
    }
  }
  return VarValue::None();
}

VarValue PapyrusLeveledBase::AddForm(VarValue self,
                                     const std::vector<VarValue>& arguments)
{
  if (arguments.size() < 2) {
    throw std::runtime_error(strName +
                             ".AddForm requires at least 2 arguments");
  }

  auto worldState = GetWorldState();
  const auto& list = GetRecordPtr(self);
  const auto& form = GetRecordPtr(arguments[0]);
  if (!worldState || !ToLeveledList(list) || !form.rec) {
    return VarValue::None();
  }

  int level = static_cast<int>(arguments[1]);
  int count = arguments.size() >= 3 ? static_cast<int>(arguments[2]) : 1;

  ScriptAddedForms::LeveledEntry entry;
  entry.formId = form.ToGlobalId(form.rec->GetId());
  entry.level = static_cast<uint32_t>(std::max(level, 1));
  entry.count = static_cast<uint32_t>(std::max(count, 1));
  worldState->scriptAddedForms.AddToLeveledList(
    list.ToGlobalId(list.rec->GetId()), entry);
  return VarValue::None();
}

VarValue PapyrusLeveledBase::Revert(VarValue self,
                                    const std::vector<VarValue>& arguments)
{
  auto worldState = GetWorldState();
  const auto& list = GetRecordPtr(self);
  if (worldState && ToLeveledList(list)) {
    worldState->scriptAddedForms.RevertLeveledList(
      list.ToGlobalId(list.rec->GetId()));
  }
  return VarValue::None();
}

void PapyrusLeveledBase::Register(
  VirtualMachine& vm, std::shared_ptr<IPapyrusCompatibilityPolicy> policy)
{
  compatibilityPolicy = policy;

  AddMethod(vm, "GetNumForms", &PapyrusLeveledBase::GetNumForms);
  AddMethod(vm, "GetNthForm", &PapyrusLeveledBase::GetNthForm);
  AddMethod(vm, "AddForm", &PapyrusLeveledBase::AddForm);
  AddMethod(vm, "Revert", &PapyrusLeveledBase::Revert);
}

PapyrusLeveledBase::PapyrusLeveledBase(const std::string& name)
  : strName(name)
{
}
