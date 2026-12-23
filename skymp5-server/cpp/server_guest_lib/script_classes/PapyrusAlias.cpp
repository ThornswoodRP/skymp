#include "PapyrusAlias.h"

#include "MpActor.h"
#include "MpObjectReference.h"
#include "Quests.h"
#include "WorldState.h"
#include "script_objects/EspmGameObject.h"
#include "script_objects/MpFormGameObject.h"
#include <spdlog/spdlog.h>

AliasGameObject* PapyrusAliasBase::AliasOf(const VarValue& self)
{
  if (self.GetType() != VarValue::kType_Object) {
    return nullptr;
  }
  return dynamic_cast<AliasGameObject*>(static_cast<IGameObject*>(self));
}

namespace {
std::shared_ptr<AliasGameObject> SharedAliasOf(AliasGameObject* alias)
{
  return alias ? alias->GetQuest()->GetAlias(alias->GetId()) : nullptr;
}

// The form id an Object argument names: a form in the world or a record.
uint32_t AliasArgumentFormId(const VarValue& value)
{
  if (auto form = GetFormPtr<MpForm>(value)) {
    return form->GetFormId();
  }
  if (value.GetType() == VarValue::kType_Object &&
      dynamic_cast<EspmGameObject*>(static_cast<IGameObject*>(value))) {
    const auto& record = GetRecordPtr(value);
    if (record.rec) {
      return record.ToGlobalId(record.rec->GetId());
    }
  }
  return 0;
}
}

VarValue PapyrusAlias::GetOwningQuest(VarValue self,
                                      const std::vector<VarValue>& arguments)
{
  auto alias = AliasOf(self);
  if (!alias) {
    return VarValue::None();
  }
  auto quest = alias->GetQuest()->GetQuests().Get(
    alias->GetQuest()->GetFormId());
  return VarValue(std::shared_ptr<IGameObject>(quest));
}

VarValue PapyrusAlias::GetName_(VarValue self,
                                const std::vector<VarValue>& arguments)
{
  auto alias = AliasOf(self);
  return VarValue(alias ? alias->GetName() : std::string());
}

VarValue PapyrusAlias::GetID(VarValue self,
                             const std::vector<VarValue>& arguments)
{
  auto alias = AliasOf(self);
  return VarValue(static_cast<int32_t>(alias ? alias->GetId() : -1));
}

VarValue PapyrusAlias::RegisterForSingleUpdate(
  VarValue self, const std::vector<VarValue>& arguments)
{
  if (arguments.size() < 1) {
    throw std::runtime_error(
      "Alias.RegisterForSingleUpdate requires one argument");
  }
  if (auto alias = SharedAliasOf(AliasOf(self))) {
    alias->GetQuest()->GetQuests().RegisterForSingleUpdate(
      alias, static_cast<double>(arguments[0]));
  }
  return VarValue::None();
}

VarValue PapyrusAlias::RegisterForUpdate(
  VarValue self, const std::vector<VarValue>& arguments)
{
  if (arguments.size() < 1) {
    throw std::runtime_error("Alias.RegisterForUpdate requires one argument");
  }
  if (auto alias = SharedAliasOf(AliasOf(self))) {
    alias->GetQuest()->GetQuests().RegisterForUpdate(
      alias, static_cast<double>(arguments[0]));
  }
  return VarValue::None();
}

VarValue PapyrusAlias::UnregisterForUpdate(
  VarValue self, const std::vector<VarValue>& arguments)
{
  if (auto alias = AliasOf(self)) {
    alias->GetQuest()->GetQuests().UnregisterForUpdate(alias);
  }
  return VarValue::None();
}

void PapyrusAlias::Register(
  VirtualMachine& vm, std::shared_ptr<IPapyrusCompatibilityPolicy> policy)
{
  compatibilityPolicy = policy;
  AddMethod(vm, "GetOwningQuest", &PapyrusAlias::GetOwningQuest);
  AddMethod(vm, "GetName", &PapyrusAlias::GetName_);
  AddMethod(vm, "GetID", &PapyrusAlias::GetID);
  AddMethod(vm, "RegisterForSingleUpdate",
            &PapyrusAlias::RegisterForSingleUpdate);
  AddMethod(vm, "RegisterForUpdate", &PapyrusAlias::RegisterForUpdate);
  AddMethod(vm, "UnregisterForUpdate", &PapyrusAlias::UnregisterForUpdate);
}

VarValue PapyrusReferenceAlias::GetReference(
  VarValue self, const std::vector<VarValue>& arguments)
{
  auto alias = AliasOf(self);
  if (!alias || !alias->GetFilledId()) {
    return VarValue::None();
  }
  auto& worldState = alias->GetQuest()->GetQuests().GetWorldState();
  auto& form = worldState.LookupFormForScript(alias->GetFilledId());
  if (!form) {
    spdlog::warn("{} holds {:x}, which is not in the world",
                 alias->GetStringID(), alias->GetFilledId());
    return VarValue::None();
  }
  return VarValue(form->ToGameObject());
}

VarValue PapyrusReferenceAlias::GetActorReference(
  VarValue self, const std::vector<VarValue>& arguments)
{
  auto reference = GetReference(self, arguments);
  if (!GetFormPtr<MpActor>(reference)) {
    return VarValue::None();
  }
  return reference;
}

VarValue PapyrusReferenceAlias::ForceRefTo(
  VarValue self, const std::vector<VarValue>& arguments)
{
  if (arguments.size() < 1) {
    throw std::runtime_error("ReferenceAlias.ForceRefTo requires one argument");
  }
  if (auto alias = AliasOf(self)) {
    alias->ForceTo(AliasArgumentFormId(arguments[0]));
  }
  return VarValue::None();
}

VarValue PapyrusReferenceAlias::Clear(VarValue self,
                                      const std::vector<VarValue>& arguments)
{
  if (auto alias = AliasOf(self)) {
    alias->Clear();
  }
  return VarValue::None();
}

void PapyrusReferenceAlias::Register(
  VirtualMachine& vm, std::shared_ptr<IPapyrusCompatibilityPolicy> policy)
{
  compatibilityPolicy = policy;
  AddMethod(vm, "GetReference", &PapyrusReferenceAlias::GetReference);
  AddMethod(vm, "GetRef", &PapyrusReferenceAlias::GetReference);
  AddMethod(vm, "GetActorReference",
            &PapyrusReferenceAlias::GetActorReference);
  AddMethod(vm, "GetActorRef", &PapyrusReferenceAlias::GetActorReference);
  AddMethod(vm, "ForceRefTo", &PapyrusReferenceAlias::ForceRefTo);
  AddMethod(vm, "Clear", &PapyrusReferenceAlias::Clear);
  AddMethod(vm, "TryToClear", &PapyrusReferenceAlias::Clear);
}

VarValue PapyrusLocationAlias::GetLocation(
  VarValue self, const std::vector<VarValue>& arguments)
{
  auto alias = AliasOf(self);
  if (!alias || !alias->GetFilledId()) {
    return VarValue::None();
  }
  auto& worldState = alias->GetQuest()->GetQuests().GetWorldState();
  auto lookup =
    worldState.GetEspm().GetBrowser().LookupById(alias->GetFilledId());
  if (!lookup.rec) {
    return VarValue::None();
  }
  return VarValue(std::make_shared<EspmGameObject>(lookup));
}

VarValue PapyrusLocationAlias::ForceLocationTo(
  VarValue self, const std::vector<VarValue>& arguments)
{
  if (arguments.size() < 1) {
    throw std::runtime_error(
      "LocationAlias.ForceLocationTo requires one argument");
  }
  if (auto alias = AliasOf(self)) {
    alias->ForceTo(AliasArgumentFormId(arguments[0]));
  }
  return VarValue::None();
}

VarValue PapyrusLocationAlias::Clear(VarValue self,
                                     const std::vector<VarValue>& arguments)
{
  if (auto alias = AliasOf(self)) {
    alias->Clear();
  }
  return VarValue::None();
}

void PapyrusLocationAlias::Register(
  VirtualMachine& vm, std::shared_ptr<IPapyrusCompatibilityPolicy> policy)
{
  compatibilityPolicy = policy;
  AddMethod(vm, "GetLocation", &PapyrusLocationAlias::GetLocation);
  AddMethod(vm, "ForceLocationTo", &PapyrusLocationAlias::ForceLocationTo);
  AddMethod(vm, "Clear", &PapyrusLocationAlias::Clear);
}
