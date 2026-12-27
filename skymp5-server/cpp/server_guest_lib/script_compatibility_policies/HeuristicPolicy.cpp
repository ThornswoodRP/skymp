#include "HeuristicPolicy.h"

#include "MpActor.h"
#include "script_objects/MpFormGameObject.h"

HeuristicPolicy::HeuristicPolicy(WorldState* worldState_)
  : worldState(worldState_)
{
}

void HeuristicPolicy::SetDefaultActor(int32_t stackId, MpActor* newActor)
{
  if (stackId < 0) {
    throw std::runtime_error("Invalid stackId was passed to SetDefaultActor");
  }

  if (stackInfo.size() <= stackId) {
    stackInfo.resize(stackId + 1);
  }
  stackInfo[stackId].ac = newActor;
}

void HeuristicPolicy::SetRunningEffect(
  int32_t stackId, std::weak_ptr<ActiveMagicEffectGameObject> effect)
{
  if (stackId < 0) {
    throw std::runtime_error("Invalid stackId was passed to SetRunningEffect");
  }
  if (stackInfo.size() <= static_cast<size_t>(stackId)) {
    stackInfo.resize(stackId + 1);
  }
  stackInfo[stackId].effect = std::move(effect);
}

std::shared_ptr<ActiveMagicEffectGameObject>
HeuristicPolicy::FindRunningEffect(int32_t stackId) const
{
  if (stackId < 0 || static_cast<size_t>(stackId) >= stackInfo.size()) {
    return nullptr;
  }
  return stackInfo[stackId].effect.lock();
}

MpActor* HeuristicPolicy::GetDefaultActor(const char* className,
                                          const char* funcName,
                                          int32_t stackId) const
{
  if (stackId < 0 || stackId >= stackInfo.size()) {
    throw std::runtime_error(
      "Invalid stackId was passed to GetDefaultActor (" +
      std::to_string(stackId) + ")");
  }

  auto& info = stackInfo[stackId];

  MpActor* actor = stackId < stackInfo.size() ? stackInfo[stackId].ac
                                              : static_cast<MpActor*>(nullptr);

  // THORNSWOOD (Thornswood #10116). A trigger still receives the actor
  // that stepped into it. Do not also name that actor as the player when
  // an NPC crosses it. Yngol Barrow compares those two to start its quest.
  if (actor && !Utils::stricmp(className, "Game") &&
      !Utils::stricmp(funcName, "GetPlayer") &&
      (!Utils::stricmp(info.currentEventName, "OnTriggerEnter") ||
       !Utils::stricmp(info.currentEventName, "OnTriggerLeave") ||
       !Utils::stricmp(info.currentEventName, "OnTrigger")) &&
      actor->GetProfileId() < 0) {
    return nullptr;
  }

  if (!actor) {
    spdlog::warn("Unable to determine Actor for '{}.{}' in '{}'", className,
                 funcName, info.currentEventName);
  }
  return actor;
}

MpActor* HeuristicPolicy::FindDefaultActor(int32_t stackId) const
{
  if (stackId < 0 || static_cast<size_t>(stackId) >= stackInfo.size()) {
    return nullptr;
  }
  return stackInfo[stackId].ac;
}

WorldState* HeuristicPolicy::GetWorldState() const
{
  return worldState;
}

void HeuristicPolicy::BeforeSendPapyrusEvent(MpForm* form,
                                             const char* eventName,
                                             const VarValue* arguments,
                                             size_t argumentsCount,
                                             int32_t stackId,
                                             MpActor* eventActor)
{
  MpActor* actor = nullptr;

  if (!Utils::stricmp(eventName, "OnActivate") && argumentsCount >= 1) {
    actor = GetFormPtr<MpActor>(arguments[0]);
  } else if (!Utils::stricmp(eventName, "OnObjectEquipped") ||
             !Utils::stricmp(eventName, "OnInit") ||
             !Utils::stricmp(eventName, "OnUpdate")) {
    actor = form ? form->AsActor() : nullptr;
  } else if ((!Utils::stricmp(eventName, "OnTriggerEnter") ||
              !Utils::stricmp(eventName, "OnTriggerLeave") ||
              !Utils::stricmp(eventName, "OnTrigger")) &&
             argumentsCount >= 1) {
    actor = GetFormPtr<MpActor>(arguments[0]);
  } else if (!Utils::stricmp(eventName, "OnHit") && argumentsCount >= 1) {
    actor = GetFormPtr<MpActor>(arguments[0]);
  }

  // THORNSWOOD (Thornswood #8192). An event whose own form and arguments
  // name no actor happens for the person it was sent for: CritterSpawn's
  // OnLoad asks Game.GetPlayer() for the person whose arrival loaded it.
  if (!actor) {
    actor = eventActor;
  }

  if (stackInfo.size() <= stackId) {
    stackInfo.resize(stackId + 1);
  }
  // A new event on this stack is no effect's until SetRunningEffect says so.
  stackInfo[stackId] = { actor, eventName, {} };
}
