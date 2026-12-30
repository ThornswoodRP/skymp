#include "PapyrusFormList.h"

#include "MagicEffectScripts.h"
#include "MpObjectReference.h"
#include "WorldState.h"
#include "script_objects/EspmGameObject.h"
#include "script_objects/MpFormGameObject.h"
#include <algorithm>

namespace {
uint32_t GetListId(const espm::LookupResult& res)
{
  return res.ToGlobalId(res.rec->GetId());
}

// The form a call names, by its global id: a record, or a reference the
// server made or keeps (a list may hold references too). 0 for none.
uint32_t GetFormArgId(const std::vector<VarValue>& arguments)
{
  if (arguments.empty() || arguments[0] == VarValue::None()) {
    return 0;
  }
  if (auto refr = GetFormPtr<MpObjectReference>(arguments[0])) {
    return refr->IsDeleted() ? 0 : refr->GetFormId();
  }
  const auto& arg = GetRecordPtr(arguments[0]);
  return arg.rec ? arg.ToGlobalId(arg.rec->GetId()) : 0;
}
}

WorldState* PapyrusFormList::GetWorldState() const
{
  return compatibilityPolicy ? compatibilityPolicy->GetWorldState() : nullptr;
}

std::vector<uint32_t> PapyrusFormList::GetForms(
  const espm::LookupResult& formList, WorldState* worldState)
{
  std::vector<uint32_t> result;
  auto formlist = espm::Convert<espm::FLST>(formList.rec);
  if (!formlist) {
    return result;
  }

  if (worldState) {
    if (auto added =
          worldState->scriptAddedForms.GetFormList(GetListId(formList))) {
      result = *added;
    }
  }

  espm::CompressedFieldsCache dummyCache;
  for (auto rawFormId : formlist->GetData(dummyCache).formIds) {
    result.push_back(formList.ToGlobalId(rawFormId));
  }
  return result;
}

std::vector<uint32_t>* PapyrusFormList::OwnFormsOf(const VarValue& self) const
{
  const auto effect = compatibilityPolicy && self.HasMetaStackId()
    ? compatibilityPolicy->FindRunningEffect(self.GetMetaStackId())
    : nullptr;
  const auto& list = GetRecordPtr(self);
  auto worldState = GetWorldState();
  if (!effect || !worldState || !espm::Convert<espm::FLST>(list.rec)) {
    return nullptr;
  }
  return &worldState->GetMagicEffectScripts().ListOf(effect->GetTargetId(),
                                                     GetListId(list));
}

std::vector<uint32_t> PapyrusFormList::FormsFor(const VarValue& self) const
{
  auto forms = GetForms(GetRecordPtr(self), GetWorldState());
  if (const auto own = OwnFormsOf(self)) {
    forms.insert(forms.begin(), own->begin(), own->end());
  }
  return forms;
}

VarValue PapyrusFormList::GetSize(VarValue self,
                                  const std::vector<VarValue>& arguments)
{
  return VarValue(static_cast<int>(FormsFor(self).size()));
}

VarValue PapyrusFormList::GetAt(VarValue self,
                                const std::vector<VarValue>& arguments)
{
  if (arguments.size() >= 1) {
    int idx = static_cast<int>(arguments[0]);
    const auto& res = GetRecordPtr(self);
    auto formIds = FormsFor(self);
    if (idx >= 0 && static_cast<int>(formIds.size()) > idx) {
      const auto formId = formIds[idx];
      if (formId >= 0xff000000) {
        // Thornswood #10115. A server-made reference has no plugin record.
        // Unmapped plugin IDs also start with FF, so only resolve a slot
        // from the world's additions, after any private prefix.
        auto world = GetWorldState();
        if (!world) {
          return VarValue::None();
        }
        const auto added = world->scriptAddedForms.GetFormList(GetListId(res));
        const auto own = OwnFormsOf(self);
        const size_t start = own ? own->size() : 0;
        const size_t slot = static_cast<size_t>(idx);
        if (!added || slot < start || slot - start >= added->size()) {
          return VarValue::None();
        }
        const auto& form = world->LookupFormByIdNoLoad(formId);
        auto ref = form ? form->AsObjectReference() : nullptr;
        return ref && !ref->IsDeleted() ? VarValue(ref->ToGameObject())
                                        : VarValue::None();
      }
      auto record = res.parent->LookupById(formId);
      if (record.rec) {
        return VarValue(std::make_shared<EspmGameObject>(record));
      }
    }
  }
  return VarValue::None();
}

VarValue PapyrusFormList::Find(VarValue self,
                               const std::vector<VarValue>& arguments) const
{
  auto formId = GetFormArgId(arguments);
  if (formId) {
    auto formIds = FormsFor(self);
    auto it = std::find(formIds.begin(), formIds.end(), formId);
    if (it != formIds.end()) {
      return VarValue(static_cast<int>(it - formIds.begin()));
    }
  }
  return VarValue(-1);
}

VarValue PapyrusFormList::HasForm(VarValue self,
                                  const std::vector<VarValue>& arguments) const
{
  return VarValue(static_cast<int>(Find(self, arguments)) >= 0);
}

VarValue PapyrusFormList::AddForm(VarValue self,
                                  const std::vector<VarValue>& arguments)
{
  auto worldState = GetWorldState();
  const auto& res = GetRecordPtr(self);
  auto formId = GetFormArgId(arguments);
  if (!worldState || !espm::Convert<espm::FLST>(res.rec) || !formId) {
    return VarValue::None();
  }

  // The game adds a form only once, the record's own included.
  if (static_cast<int>(Find(self, arguments)) < 0) {
    if (const auto own = OwnFormsOf(self)) {
      own->insert(own->begin(), formId);
      return VarValue::None();
    }
    worldState->scriptAddedForms.AddToFormList(GetListId(res), formId);
  }
  return VarValue::None();
}

VarValue PapyrusFormList::RemoveAddedForm(
  VarValue self, const std::vector<VarValue>& arguments)
{
  auto worldState = GetWorldState();
  const auto& res = GetRecordPtr(self);
  auto formId = GetFormArgId(arguments);
  if (const auto own = OwnFormsOf(self); own && std::erase(*own, formId)) {
    return VarValue::None();
  }
  if (worldState && espm::Convert<espm::FLST>(res.rec) && formId) {
    worldState->scriptAddedForms.RemoveFromFormList(GetListId(res), formId);
  }
  return VarValue::None();
}

VarValue PapyrusFormList::Revert(VarValue self,
                                 const std::vector<VarValue>& arguments)
{
  auto worldState = GetWorldState();
  const auto& res = GetRecordPtr(self);
  if (const auto own = OwnFormsOf(self)) {
    own->clear();
    return VarValue::None();
  }
  if (worldState && espm::Convert<espm::FLST>(res.rec)) {
    worldState->scriptAddedForms.RevertFormList(GetListId(res));
  }
  return VarValue::None();
}

void PapyrusFormList::Register(
  VirtualMachine& vm, std::shared_ptr<IPapyrusCompatibilityPolicy> policy)
{
  compatibilityPolicy = policy;

  AddMethod(vm, "GetSize", &PapyrusFormList::GetSize);
  AddMethod(vm, "GetAt", &PapyrusFormList::GetAt);
  AddMethod(vm, "Find", &PapyrusFormList::Find);
  AddMethod(vm, "HasForm", &PapyrusFormList::HasForm);
  AddMethod(vm, "AddForm", &PapyrusFormList::AddForm);
  AddMethod(vm, "RemoveAddedForm", &PapyrusFormList::RemoveAddedForm);
  AddMethod(vm, "Revert", &PapyrusFormList::Revert);
}
