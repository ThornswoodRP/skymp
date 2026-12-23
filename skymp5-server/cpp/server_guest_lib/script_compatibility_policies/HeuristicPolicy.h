#pragma once
#include "IPapyrusCompatibilityPolicy.h"

#include "MagicEffectScripts.h"
#include "MpActor.h"
#include "papyrus-vm/Utils.h"
#include "papyrus-vm/VirtualMachine.h"
#include "script_objects/MpFormGameObject.h"
#include <memory>
#include <vector>

class HeuristicPolicy : public IPapyrusCompatibilityPolicy
{
public:
  explicit HeuristicPolicy(WorldState* worldState_);

  MpActor* GetDefaultActor(const char* className, const char* funcName,
                           int32_t stackId) const override;

  WorldState* GetWorldState() const override;

  void SetDefaultActor(int32_t stackId, MpActor* actor) override;

  MpActor* FindDefaultActor(int32_t stackId) const override;

  void BeforeSendPapyrusEvent(MpForm* form, const char* eventName,
                              const VarValue* arguments, size_t argumentsCount,
                              int32_t stackId, MpActor* eventActor) override;

  void SetRunningEffect(
    int32_t stackId,
    std::weak_ptr<ActiveMagicEffectGameObject> effect) override;

  std::shared_ptr<ActiveMagicEffectGameObject> FindRunningEffect(
    int32_t stackId) const override;

private:
  struct StackInfo
  {
    MpActor* ac = nullptr;
    const char* currentEventName = "";
    std::weak_ptr<ActiveMagicEffectGameObject> effect;
  };
  std::vector<StackInfo> stackInfo;
  WorldState* const worldState;
};
