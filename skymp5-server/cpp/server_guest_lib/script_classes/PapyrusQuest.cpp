#include "PapyrusQuest.h"

#include "Quests.h"
#include "WorldState.h"
#include "script_objects/EspmGameObject.h"
#include <spdlog/spdlog.h>

std::shared_ptr<QuestGameObject> PapyrusQuest::Resolve(
  const VarValue& self) const
{
  auto worldState =
    compatibilityPolicy ? compatibilityPolicy->GetWorldState() : nullptr;
  const auto& record = GetRecordPtr(self);
  if (!worldState || !record.rec ||
      record.rec->GetType() != espm::QUST::kType) {
    return nullptr;
  }
  // Every quest has one object, whichever way a script got hold of it.
  return worldState->GetQuests().Get(record.ToGlobalId(record.rec->GetId()));
}

MpActor* PapyrusQuest::ActorOf(const VarValue& self) const
{
  return compatibilityPolicy
    ? compatibilityPolicy->FindDefaultActor(self.GetMetaStackId())
    : nullptr;
}

VarValue PapyrusQuest::GetStage(VarValue self,
                                const std::vector<VarValue>& arguments)
{
  return GetCurrentStageID(self, arguments);
}

VarValue PapyrusQuest::GetCurrentStageID(
  VarValue self, const std::vector<VarValue>& arguments)
{
  auto quest = Resolve(self);
  return VarValue(static_cast<int32_t>(quest ? quest->GetCurrentStage() : 0));
}

VarValue PapyrusQuest::SetStage(VarValue self,
                                const std::vector<VarValue>& arguments)
{
  if (arguments.size() < 1) {
    throw std::runtime_error("Quest.SetStage requires one argument");
  }
  auto quest = Resolve(self);
  if (!quest) {
    return VarValue(false);
  }
  return VarValue(
    quest->SetStage(static_cast<int32_t>(arguments[0]), ActorOf(self)));
}

VarValue PapyrusQuest::GetStageDone(VarValue self,
                                    const std::vector<VarValue>& arguments)
{
  if (arguments.size() < 1) {
    throw std::runtime_error("Quest.GetStageDone requires one argument");
  }
  auto quest = Resolve(self);
  return VarValue(quest &&
                  quest->IsStageDone(static_cast<int32_t>(arguments[0])));
}

VarValue PapyrusQuest::Start(VarValue self,
                             const std::vector<VarValue>& arguments)
{
  auto quest = Resolve(self);
  return VarValue(quest && quest->Start(ActorOf(self)));
}

VarValue PapyrusQuest::Stop(VarValue self,
                            const std::vector<VarValue>& arguments)
{
  if (auto quest = Resolve(self)) {
    quest->Stop();
  }
  return VarValue::None();
}

VarValue PapyrusQuest::Reset(VarValue self,
                             const std::vector<VarValue>& arguments)
{
  if (auto quest = Resolve(self)) {
    quest->Reset();
  }
  return VarValue::None();
}

VarValue PapyrusQuest::IsRunning(VarValue self,
                                 const std::vector<VarValue>& arguments)
{
  auto quest = Resolve(self);
  return VarValue(quest && quest->IsRunning());
}

// The server starts and stops a quest at once, so it is never between.
VarValue PapyrusQuest::IsStarting(VarValue self,
                                  const std::vector<VarValue>& arguments)
{
  return VarValue(false);
}

VarValue PapyrusQuest::IsStopping(VarValue self,
                                  const std::vector<VarValue>& arguments)
{
  return VarValue(false);
}

VarValue PapyrusQuest::IsStopped(VarValue self,
                                 const std::vector<VarValue>& arguments)
{
  auto quest = Resolve(self);
  return VarValue(!quest || !quest->IsRunning());
}

VarValue PapyrusQuest::IsCompleted(VarValue self,
                                   const std::vector<VarValue>& arguments)
{
  auto quest = Resolve(self);
  return VarValue(quest && quest->IsCompleted());
}

VarValue PapyrusQuest::CompleteQuest(VarValue self,
                                     const std::vector<VarValue>& arguments)
{
  if (auto quest = Resolve(self)) {
    quest->CompleteQuest();
  }
  return VarValue::None();
}

VarValue PapyrusQuest::GetAlias(VarValue self,
                                const std::vector<VarValue>& arguments)
{
  if (arguments.size() < 1) {
    throw std::runtime_error("Quest.GetAlias requires one argument");
  }
  auto quest = Resolve(self);
  if (!quest) {
    return VarValue::None();
  }
  auto alias = quest->GetAlias(static_cast<int32_t>(arguments[0]));
  return alias ? VarValue(std::shared_ptr<IGameObject>(alias))
               : VarValue::None();
}

VarValue PapyrusQuest::RegisterForSingleUpdate(
  VarValue self, const std::vector<VarValue>& arguments)
{
  if (arguments.size() < 1) {
    throw std::runtime_error(
      "Quest.RegisterForSingleUpdate requires one argument");
  }
  if (auto quest = Resolve(self)) {
    quest->GetQuests().RegisterForSingleUpdate(
      quest, static_cast<double>(arguments[0]));
  }
  return VarValue::None();
}

VarValue PapyrusQuest::RegisterForUpdate(
  VarValue self, const std::vector<VarValue>& arguments)
{
  if (arguments.size() < 1) {
    throw std::runtime_error("Quest.RegisterForUpdate requires one argument");
  }
  if (auto quest = Resolve(self)) {
    quest->GetQuests().RegisterForUpdate(quest,
                                         static_cast<double>(arguments[0]));
  }
  return VarValue::None();
}

VarValue PapyrusQuest::UnregisterForUpdate(
  VarValue self, const std::vector<VarValue>& arguments)
{
  if (auto quest = Resolve(self)) {
    quest->GetQuests().UnregisterForUpdate(quest.get());
  }
  return VarValue::None();
}

void PapyrusQuest::Register(
  VirtualMachine& vm, std::shared_ptr<IPapyrusCompatibilityPolicy> policy)
{
  compatibilityPolicy = policy;

  AddMethod(vm, "GetStage", &PapyrusQuest::GetStage);
  AddMethod(vm, "GetCurrentStageID", &PapyrusQuest::GetCurrentStageID);
  AddMethod(vm, "SetStage", &PapyrusQuest::SetStage);
  AddMethod(vm, "SetCurrentStageID", &PapyrusQuest::SetStage);
  AddMethod(vm, "GetStageDone", &PapyrusQuest::GetStageDone);
  AddMethod(vm, "IsStageDone", &PapyrusQuest::GetStageDone);
  AddMethod(vm, "Start", &PapyrusQuest::Start);
  AddMethod(vm, "Stop", &PapyrusQuest::Stop);
  AddMethod(vm, "Reset", &PapyrusQuest::Reset);
  AddMethod(vm, "IsRunning", &PapyrusQuest::IsRunning);
  AddMethod(vm, "IsStarting", &PapyrusQuest::IsStarting);
  AddMethod(vm, "IsStopping", &PapyrusQuest::IsStopping);
  AddMethod(vm, "IsStopped", &PapyrusQuest::IsStopped);
  AddMethod(vm, "IsCompleted", &PapyrusQuest::IsCompleted);
  AddMethod(vm, "CompleteQuest", &PapyrusQuest::CompleteQuest);
  AddMethod(vm, "GetAlias", &PapyrusQuest::GetAlias);
  AddMethod(vm, "RegisterForSingleUpdate",
            &PapyrusQuest::RegisterForSingleUpdate);
  AddMethod(vm, "RegisterForUpdate", &PapyrusQuest::RegisterForUpdate);
  AddMethod(vm, "UnregisterForUpdate", &PapyrusQuest::UnregisterForUpdate);
}
