#include "PapyrusFormList.h"

#include "MpObjectReference.h"
#include "script_objects/EspmGameObject.h"
#include "script_objects/MpFormGameObject.h"

VarValue PapyrusFormList::GetSize(VarValue self,
                                  const std::vector<VarValue>& arguments)
{
  espm::CompressedFieldsCache dummyCache;

  const auto& res = GetRecordPtr(self);
  if (auto formlist = espm::Convert<espm::FLST>(res.rec)) {
    int size = static_cast<int>(formlist->GetData(dummyCache).formIds.size());
    return VarValue(size);
  }
  return VarValue(0);
}

VarValue PapyrusFormList::GetAt(VarValue self,
                                const std::vector<VarValue>& arguments)
{
  espm::CompressedFieldsCache dummyCache;

  if (arguments.size() >= 1) {
    int idx = static_cast<int>(arguments[0]);
    const auto& res = GetRecordPtr(self);
    if (auto formlist = espm::Convert<espm::FLST>(res.rec)) {
      auto formIds = formlist->GetData(dummyCache).formIds;
      if (idx >= 0 && static_cast<int>(formIds.size()) > idx) {
        auto formId = res.ToGlobalId(formIds[idx]);
        auto record = res.parent->LookupById(formId);
        return VarValue(std::make_shared<EspmGameObject>(record));
      }
    }
  }
  return VarValue::None();
}

VarValue PapyrusFormList::Find(VarValue self,
                               const std::vector<VarValue>& arguments) const
{
  espm::CompressedFieldsCache dummyCache;

  if (arguments.size() >= 1) {
    const auto& res = GetRecordPtr(self);
    if (auto formlist = espm::Convert<espm::FLST>(res.rec)) {
      const auto& arg = GetRecordPtr(arguments[0]);
      if (arg.rec != nullptr) {
        auto formId = arg.ToGlobalId(arg.rec->GetId());
        auto data = formlist->GetData(dummyCache).formIds;
        for (int i = 0; i < data.size(); i++) {
          if (data[i] == formId) {
            return VarValue(i);
          }
        }
      }
    }
  }

  return VarValue::None();
}

VarValue PapyrusFormList::HasForm(VarValue self,
                                  const std::vector<VarValue>& arguments) const
{
  if (arguments.empty() || arguments[0] == VarValue::None()) {
    return VarValue(false);
  }
  const auto& res = GetRecordPtr(self);
  const auto formlist = espm::Convert<espm::FLST>(res.rec);
  if (!formlist) {
    return VarValue(false);
  }
  // The form asked about, by its global id: a record, or a reference the
  // server made or keeps (a list may hold references too).
  uint32_t formId = 0;
  const auto& arg = GetRecordPtr(arguments[0]);
  if (arg.rec) {
    formId = arg.ToGlobalId(arg.rec->GetId());
  } else if (auto refr = GetFormPtr<MpObjectReference>(arguments[0])) {
    formId = refr->GetFormId();
  }
  if (!formId) {
    return VarValue(false);
  }
  espm::CompressedFieldsCache cache;
  for (uint32_t listed : formlist->GetData(cache).formIds) {
    if (res.ToGlobalId(listed) == formId) {
      return VarValue(true);
    }
  }
  return VarValue(false);
}

void PapyrusFormList::Register(
  VirtualMachine& vm, std::shared_ptr<IPapyrusCompatibilityPolicy> policy)
{
  AddMethod(vm, "GetSize", &PapyrusFormList::GetSize);
  AddMethod(vm, "GetAt", &PapyrusFormList::GetAt);
  AddMethod(vm, "Find", &PapyrusFormList::Find);
  AddMethod(vm, "HasForm", &PapyrusFormList::HasForm);
}
