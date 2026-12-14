#include "MagicEffectScripts.h"

#include "MpActor.h"
#include "Quests.h"
#include "ScriptVariablesHolder.h"
#include "WorldState.h"
#include <algorithm>
#include <chrono>
#include <cstring>
#include <fmt/format.h>
#include <fmt/ranges.h>
#include <spdlog/spdlog.h>

ActiveMagicEffectGameObject::ActiveMagicEffectGameObject(
  uint32_t targetId_, uint32_t casterId_, uint32_t baseEffectId_,
  const espm::Effects::Effect& effect)
  : targetId(targetId_)
  , casterId(casterId_)
  , baseEffectId(baseEffectId_)
  , magnitude(effect.magnitude)
  , duration(static_cast<float>(effect.duration))
{
  stringId = fmt::format("magic effect {:x} on {:x}", baseEffectId, targetId);
}

bool ActiveMagicEffectGameObject::EqualsByValue(const IGameObject& obj) const
{
  return &obj == this;
}

const char* ActiveMagicEffectGameObject::GetStringID()
{
  return stringId.data();
}

const std::vector<std::shared_ptr<ActivePexInstance>>&
ActiveMagicEffectGameObject::ListActivePexInstances() const
{
  return scripts;
}

void ActiveMagicEffectGameObject::AddScript(
  std::shared_ptr<ActivePexInstance> script) noexcept
{
  scripts.push_back(script);
}

MagicEffectScripts::MagicEffectScripts(WorldState& worldState_)
  : worldState(worldState_)
{
}

void MagicEffectScripts::OnEffectApplied(MpActor& target, MpActor* caster,
                                         const espm::Effects::Effect& effect)
{
  if (!worldState.HasEspm()) {
    return;
  }
  auto& br = worldState.GetEspm().GetBrowser();
  auto& cache = worldState.GetEspmCache();
  auto lookup = br.LookupById(effect.effectId);
  if (!lookup.rec || lookup.rec->GetType() != "MGEF") {
    return;
  }

  espm::ScriptData scriptData;
  lookup.rec->GetScriptData(&scriptData, cache);
  if (scriptData.scripts.empty()) {
    return;
  }

  const uint32_t baseEffectId = lookup.ToGlobalId(lookup.rec->GetId());
  auto activeEffect = std::make_shared<ActiveMagicEffectGameObject>(
    target.GetFormId(), caster ? caster->GetFormId() : target.GetFormId(),
    baseEffectId, effect);

  auto& vm = worldState.GetPapyrusVm();
  std::vector<VirtualMachine::ScriptInfo> infos;
  for (auto& script : scriptData.scripts) {
    auto missing = FindMissingScript(vm, script.scriptName);
    if (!missing.empty()) {
      if (worldState.FirstAskForMissingScript(missing)) {
        spdlog::warn("{}: script '{}' not found in the script storage "
                     "(said once per script)",
                     activeEffect->GetStringID(), missing);
      }
      continue;
    }
    infos.push_back({ script.scriptName,
                      std::make_shared<ScriptVariablesHolder>(
                        script.scriptName, lookup, espm::LookupResult(), &br,
                        &cache, &worldState) });
  }
  if (infos.empty()) {
    return;
  }
  vm.AddObject(activeEffect, infos);

  std::vector<std::string> names;
  for (auto& instance : activeEffect->scripts) {
    names.push_back(instance->GetSourcePexName());
  }
  spdlog::info("{} started on the server, its scripts [{}]",
               activeEffect->GetStringID(), fmt::join(names, ", "));

  effectsByTarget[target.GetFormId()].push_back(activeEffect);
  SendEvent(activeEffect, "OnEffectStart");

  if (activeEffect->IsFinished()) {
    return; // Dispelled by its own OnEffectStart.
  }
  if (effect.duration == 0) {
    Finish(activeEffect);
    return;
  }

  uint32_t timerId = 0;
  std::weak_ptr<ActiveMagicEffectGameObject> weak = activeEffect;
  worldState
    .SetEffectTimer(std::chrono::seconds(effect.duration), &timerId)
    .Then([this, weak](const Viet::Void&) {
      if (auto activeEffect = weak.lock()) {
        activeEffect->finishTimerId.reset();
        Finish(activeEffect);
      }
    });
  activeEffect->finishTimerId = timerId;
}

void MagicEffectScripts::Finish(
  const std::shared_ptr<ActiveMagicEffectGameObject>& effect)
{
  if (!effect || effect->finished) {
    return;
  }
  effect->finished = true;
  if (effect->finishTimerId) {
    worldState.RemoveEffectTimer(*effect->finishTimerId);
    effect->finishTimerId.reset();
  }
  UnregisterForUpdate(effect.get());

  SendEvent(effect, "OnEffectFinish");

  auto it = effectsByTarget.find(effect->GetTargetId());
  if (it != effectsByTarget.end()) {
    auto& list = it->second;
    list.erase(std::remove(list.begin(), list.end(), effect), list.end());
    if (list.empty()) {
      effectsByTarget.erase(it);
    }
  }
  spdlog::info("{} finished", effect->GetStringID());

  // THORNSWOOD (Thornswood #8379). The script machine lets go of the effect;
  // it goes with its scripts once nothing holds it (a function of its
  // scripts still running or waiting holds it until that function returns).
  worldState.GetPapyrusVm().RemoveObject(effect);
}

std::vector<std::shared_ptr<ActiveMagicEffectGameObject>>
MagicEffectScripts::EffectsOn(uint32_t targetId) const
{
  auto it = effectsByTarget.find(targetId);
  if (it == effectsByTarget.end()) {
    return {};
  }
  return it->second;
}

std::shared_ptr<ActiveMagicEffectGameObject> MagicEffectScripts::Find(
  ActiveMagicEffectGameObject* effect) const
{
  if (!effect) {
    return nullptr;
  }
  for (auto& candidate : EffectsOn(effect->GetTargetId())) {
    if (candidate.get() == effect) {
      return candidate;
    }
  }
  return nullptr;
}

void MagicEffectScripts::RegisterForSingleUpdate(
  ActiveMagicEffectGameObject* effect, double seconds)
{
  auto shared = Find(effect);
  if (!shared) {
    return;
  }
  UnregisterForUpdate(effect);
  uint32_t timerId = 0;
  auto promise = worldState.SetTimer(
    std::chrono::milliseconds(static_cast<int64_t>(seconds * 1000.0)),
    &timerId);
  updateTimers[effect] = timerId;
  std::weak_ptr<ActiveMagicEffectGameObject> weak = shared;
  promise.Then([this, weak, timerId](const Viet::Void&) {
    auto activeEffect = weak.lock();
    if (!activeEffect) {
      return;
    }
    auto it = updateTimers.find(activeEffect.get());
    if (it == updateTimers.end() || it->second != timerId) {
      return;
    }
    updateTimers.erase(it);
    SendEvent(activeEffect, "OnUpdate");
  });
}

void MagicEffectScripts::UnregisterForUpdate(
  ActiveMagicEffectGameObject* effect)
{
  auto it = updateTimers.find(effect);
  if (it != updateTimers.end()) {
    worldState.RemoveTimer(it->second);
    updateTimers.erase(it);
  }
}

void MagicEffectScripts::SendEvent(
  const std::shared_ptr<ActiveMagicEffectGameObject>& effect,
  const char* eventName)
{
  auto& target = worldState.LookupFormById(effect->GetTargetId());
  auto& caster = worldState.LookupFormById(effect->GetCasterId());
  auto targetActor = target ? target->AsActor() : nullptr;

  std::vector<VarValue> args;
  if (strcmp(eventName, "OnUpdate") != 0) {
    // OnEffectStart(Actor akTarget, Actor akCaster), and OnEffectFinish.
    args = { target ? VarValue(target->ToGameObject()) : VarValue::None(),
             caster ? VarValue(caster->ToGameObject()) : VarValue::None() };
  }
  worldState.SendScriptObjectEvent(effect, eventName, args, target.get(),
                                   targetActor);
}
