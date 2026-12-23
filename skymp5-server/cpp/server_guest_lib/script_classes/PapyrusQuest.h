#pragma once
#include "IPapyrusClass.h"

class QuestGameObject;

// THORNSWOOD (Thornswood #8191). Quest's natives on the server's quest
// objects (Quests.h). GetStage answered 0 for every quest, and the rest
// were missing.
class PapyrusQuest final : public IPapyrusClass<PapyrusQuest>
{
public:
  const char* GetName() override { return "Quest"; }

  // GetStage, SetStage and GetStageDone are Papyrus in the game's Quest.pex
  // around the three natives after them; the server answers them itself.
  VarValue GetStage(VarValue self, const std::vector<VarValue>& arguments);
  VarValue GetCurrentStageID(VarValue self,
                             const std::vector<VarValue>& arguments);
  VarValue SetStage(VarValue self, const std::vector<VarValue>& arguments);
  VarValue GetStageDone(VarValue self, const std::vector<VarValue>& arguments);

  VarValue Start(VarValue self, const std::vector<VarValue>& arguments);
  VarValue Stop(VarValue self, const std::vector<VarValue>& arguments);
  VarValue Reset(VarValue self, const std::vector<VarValue>& arguments);
  VarValue IsRunning(VarValue self, const std::vector<VarValue>& arguments);
  VarValue IsStarting(VarValue self, const std::vector<VarValue>& arguments);
  VarValue IsStopping(VarValue self, const std::vector<VarValue>& arguments);
  VarValue IsStopped(VarValue self, const std::vector<VarValue>& arguments);
  VarValue IsCompleted(VarValue self, const std::vector<VarValue>& arguments);
  VarValue CompleteQuest(VarValue self,
                         const std::vector<VarValue>& arguments);
  VarValue GetAlias(VarValue self, const std::vector<VarValue>& arguments);

  VarValue RegisterForSingleUpdate(VarValue self,
                                   const std::vector<VarValue>& arguments);
  VarValue RegisterForUpdate(VarValue self,
                             const std::vector<VarValue>& arguments);
  VarValue UnregisterForUpdate(VarValue self,
                               const std::vector<VarValue>& arguments);

  void Register(VirtualMachine& vm,
                std::shared_ptr<IPapyrusCompatibilityPolicy> policy) override;

private:
  std::shared_ptr<QuestGameObject> Resolve(const VarValue& self) const;
  MpActor* ActorOf(const VarValue& self) const;
};
