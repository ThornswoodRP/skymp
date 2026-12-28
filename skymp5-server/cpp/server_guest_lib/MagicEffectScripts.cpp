#include "MagicEffectScripts.h"

#include "MpActor.h"
#include "Quests.h"
#include "ScriptVariablesHolder.h"
#include "WorldState.h"
#include "libespm/espm.h"
#include "papyrus-vm/PexScript.h"
#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstring>
#include <fmt/format.h>
#include <fmt/ranges.h>
#include <set>
#include <spdlog/spdlog.h>

ActiveMagicEffectGameObject::ActiveMagicEffectGameObject(
  uint32_t targetId_, uint32_t casterId_, uint32_t baseEffectId_,
  const espm::Effects::Effect& effect, uint32_t spellId_)
  : targetId(targetId_)
  , casterId(casterId_)
  , baseEffectId(baseEffectId_)
  , magnitude(effect.magnitude)
  , duration(static_cast<float>(effect.duration))
  , spellId(spellId_)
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

namespace {
// The functions a script and its parents call that are neither the server's
// natives nor written in those scripts, by name.
std::set<CIString> FunctionsMissingFor(const VirtualMachine& vm,
                                       const std::string& scriptName)
{
  std::set<CIString> methods;
  for (const auto& className : vm.ListClasses()) {
    methods.merge(vm.ListMethods(className));
  }
  std::vector<std::shared_ptr<PexScript>> chain;
  for (auto name = scriptName; !name.empty();) {
    const auto pex = vm.GetPexByName(name);
    if (!pex.fn) {
      break;
    }
    chain.push_back(pex.fn());
    name = chain.back()->objectTable[0].parentClassName;
  }
  for (const auto& pex : chain) {
    for (const auto& state : pex->objectTable[0].states) {
      for (const auto& function : state.functions) {
        if (!function.function.IsNative()) {
          methods.insert(function.name.data());
        }
      }
    }
  }

  std::set<CIString> missing;
  for (const auto& pex : chain) {
    for (const auto& state : pex->objectTable[0].states) {
      for (const auto& function : state.functions) {
        for (const auto& call : function.function.code.instructions) {
          if (call.op == FunctionCode::kOp_CallMethod) {
            const CIString called(static_cast<const char*>(call.args.at(0)));
            // The state events a script may leave out (CallMethod's own
            // rule in ActivePexInstance).
            if (called != "onBeginState" && called != "onEndState" &&
                !methods.count(called)) {
              missing.insert(called);
            }
          } else if (call.op == FunctionCode::kOp_CallStatic) {
            const CIString className(
              static_cast<const char*>(call.args.at(0)));
            const CIString called(static_cast<const char*>(call.args.at(1)));
            if (!vm.GetFunctionImplementation(className, called, true) &&
                !vm.GetFunctionImplementation("", called, true)) {
              missing.insert(className + "." + called);
            }
          }
        }
      }
    }
  }
  return missing;
}
}

MagicEffectScripts::MagicEffectScripts(WorldState& worldState_)
  : worldState(worldState_)
{
}

void MagicEffectScripts::OnEffectApplied(MpActor& target, MpActor* caster,
                                         const espm::Effects::Effect& effect,
                                         bool streamed, uint32_t spellId)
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
  const uint32_t casterId =
    caster ? caster->GetFormId() : target.GetFormId();
  const auto already = EffectsOn(target.GetFormId());
  if (streamed && effect.duration > 0) {
    for (const auto& held : already) {
      if (held->GetBaseEffectId() == baseEffectId &&
          held->GetCasterId() == casterId && held->finishTimerId) {
        ArmFinish(held, effect.duration);
        return;
      }
    }
  }
  if (const auto magic = espm::Convert<espm::MGEF>(lookup.rec);
      magic->GetData(cache).data.IsFlagSet(espm::MGEF::Flags::DispelEffects)) {
    const auto keywords = lookup.GetGlobalKeywordIds(cache);
    for (const auto& held : already) {
      const auto theirs =
        br.LookupById(held->GetBaseEffectId()).GetGlobalKeywordIds(cache);
      if (std::any_of(theirs.begin(), theirs.end(), [&](uint32_t id) {
            return std::find(keywords.begin(), keywords.end(), id) !=
              keywords.end();
          })) {
        Finish(held);
      }
    }
  }

  // Thornswood #10588. A spell cast on somebody who is still under it takes
  // its own place, as in the game: Orc Strength twice is Orc Strength once.
  if (spellId != 0 && effect.duration > 0) {
    for (const auto& held : already) {
      if (held->GetBaseEffectId() == baseEffectId &&
          held->GetSpellId() == spellId && held->GetCasterId() == casterId) {
        Finish(held);
      }
    }
  }

  auto activeEffect = std::make_shared<ActiveMagicEffectGameObject>(
    target.GetFormId(), casterId, baseEffectId, effect, spellId);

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

  ArmFinish(activeEffect, effect.duration);
}

void MagicEffectScripts::ArmFinish(
  const std::shared_ptr<ActiveMagicEffectGameObject>& activeEffect,
  uint32_t seconds)
{
  if (activeEffect->finishTimerId) {
    worldState.RemoveEffectTimer(*activeEffect->finishTimerId);
  }
  uint32_t timerId = 0;
  std::weak_ptr<ActiveMagicEffectGameObject> weak = activeEffect;
  worldState.SetEffectTimer(std::chrono::seconds(seconds), &timerId)
    .Then([this, weak](const Viet::Void&) {
      if (auto activeEffect = weak.lock()) {
        activeEffect->finishTimerId.reset();
        Finish(activeEffect);
      }
    });
  activeEffect->finishTimerId = timerId;
}

bool MagicEffectScripts::CanRunWhole(uint32_t effectId)
{
  if (const auto it = runsWhole.find(effectId); it != runsWhole.end()) {
    return it->second;
  }
  const auto lookup =
    worldState.GetEspm().GetBrowser().LookupById(effectId);
  bool whole = false;
  if (lookup.rec && lookup.rec->GetType() == "MGEF") {
    espm::ScriptData scriptData;
    lookup.rec->GetScriptData(&scriptData, worldState.GetEspmCache());
    whole = !scriptData.scripts.empty();
    auto& vm = worldState.GetPapyrusVm();
    for (const auto& script : scriptData.scripts) {
      if (const auto absent = FindMissingScript(vm, script.scriptName);
          !absent.empty()) {
        if (worldState.FirstAskForMissingScript(absent)) {
          spdlog::warn("magic effect {:x}: script '{}' not found in the "
                       "script storage (said once per script)",
                       effectId, absent);
        }
        whole = false;
        continue;
      }
      std::vector<std::string> missing;
      for (const auto& name : FunctionsMissingFor(vm, script.scriptName)) {
        missing.push_back(name.data());
      }
      if (!missing.empty()) {
        spdlog::warn("magic effect {:x} does not start on the server when "
                     "its spell lands: its script {} calls [{}], which the "
                     "server lacks (said once per effect)",
                     effectId, script.scriptName, fmt::join(missing, ", "));
        whole = false;
      }
    }
  }
  runsWhole[effectId] = whole;
  return whole;
}

void MagicEffectScripts::EndOnDeath(uint32_t targetId)
{
  ForgetForFights(targetId);
  for (const auto& effect : EffectsOn(targetId)) {
    const auto data =
      espm::GetData<espm::MGEF>(effect->GetBaseEffectId(), &worldState);
    if (!data.data.IsFlagSet(espm::MGEF::Flags::NoDeathDispel)) {
      Finish(effect);
    }
  }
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
  RegisterUpdate(effect, seconds, false);
}

void MagicEffectScripts::RegisterForUpdate(ActiveMagicEffectGameObject* effect,
                                           double seconds)
{
  RegisterUpdate(effect, seconds, true);
}

void MagicEffectScripts::RegisterUpdate(ActiveMagicEffectGameObject* effect,
                                        double seconds, bool repeats)
{
  auto shared = Find(effect);
  if (!shared) {
    return;
  }
  const auto wait = SavedScripts::UpdateMs(seconds, repeats);
  ArmUpdate(shared, wait, repeats ? wait : 0);
}

void MagicEffectScripts::ArmUpdate(
  const std::shared_ptr<ActiveMagicEffectGameObject>& effect, int64_t waitMs,
  int64_t intervalMs)
{
  UnregisterForUpdate(effect.get());
  uint32_t timerId = 0;
  auto promise =
    worldState.SetTimer(std::chrono::milliseconds(waitMs), &timerId);
  updateTimers[effect.get()] = timerId;
  std::weak_ptr<ActiveMagicEffectGameObject> weak = effect;
  promise.Then([this, weak, timerId, intervalMs](const Viet::Void&) {
    auto activeEffect = weak.lock();
    if (!activeEffect) {
      return;
    }
    auto it = updateTimers.find(activeEffect.get());
    if (it == updateTimers.end() || it->second != timerId) {
      return;
    }
    updateTimers.erase(it);
    // The next one waits before this one is sent, so its OnUpdate can stop
    // them, register another or end the effect, which stops them too.
    if (intervalMs) {
      ArmUpdate(activeEffect, intervalMs, intervalMs);
    }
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

namespace {
std::string LowerCase(std::string text)
{
  std::transform(text.begin(), text.end(), text.begin(),
                 [](unsigned char c) { return std::tolower(c); });
  return text;
}
}

void MagicEffectScripts::RegisterForAnimationEvent(
  ActiveMagicEffectGameObject* effect, uint32_t senderId,
  const std::string& event)
{
  if (const auto held = Find(effect)) {
    held->animationEvents.insert({ senderId, LowerCase(event) });
  }
}

void MagicEffectScripts::UnregisterForAnimationEvent(
  ActiveMagicEffectGameObject* effect, uint32_t senderId,
  const std::string& event)
{
  if (const auto held = Find(effect)) {
    held->animationEvents.erase({ senderId, LowerCase(event) });
  }
}

void MagicEffectScripts::OnAnimationEvent(uint32_t senderId, const char* event)
{
  const auto wanted = std::make_pair(senderId, LowerCase(event));
  for (const auto& effect : EffectsOn(senderId)) {
    const auto sender = worldState.LookupFormById(senderId);
    if (!sender) {
      return;
    }
    if (!effect->finished && effect->animationEvents.count(wanted)) {
      SendEvent(
        effect, "OnAnimationEvent",
        { VarValue(sender->ToGameObject()), VarValue(std::string(event)) });
    }
  }
}

void MagicEffectScripts::KeepForFights(uint32_t actorId, uint32_t spellId,
                                       const espm::Effects::Effect& effect)
{
  auto& kept = forFights[actorId];
  std::erase_if(kept, [&](const ForFights& one) {
    return one.spellId == spellId && one.effect.effectId == effect.effectId;
  });
  kept.push_back(
    { spellId, effect,
      worldState.GetTimerNow() + std::chrono::seconds(effect.duration) });
}

void MagicEffectScripts::OnFightBegins(uint32_t actorId)
{
  if (!forFights.count(actorId)) {
    return;
  }
  // Once whatever began the fight is done with the actor: this is asked in
  // the middle of a blow or a spell's landing.
  worldState.SetEffectTimer(std::chrono::milliseconds(0))
    .Then([this, actorId](const Viet::Void&) {
      const auto it = forFights.find(actorId);
      if (it == forFights.end()) {
        return;
      }
      const auto now = worldState.GetTimerNow();
      std::erase_if(it->second,
                    [&](const ForFights& one) { return one.until <= now; });
      const auto kept = it->second;
      if (kept.empty()) {
        forFights.erase(it);
      }
      for (const auto& one : kept) {
        const auto form = worldState.LookupFormById(actorId);
        const auto actor = form ? form->AsActor() : nullptr;
        if (!actor || actor->IsDead()) {
          return;
        }
        auto effect = one.effect;
        effect.duration = static_cast<uint32_t>(std::max<int64_t>(
          1,
          std::chrono::duration_cast<std::chrono::seconds>(one.until - now)
            .count()));
        OnEffectApplied(*actor, actor, effect, false, one.spellId);
      }
    });
}

void MagicEffectScripts::ForgetForFights(uint32_t actorId, uint32_t spellId)
{
  const auto it = forFights.find(actorId);
  if (it == forFights.end()) {
    return;
  }
  std::erase_if(it->second, [spellId](const ForFights& one) {
    return spellId == 0 || one.spellId == spellId;
  });
  if (it->second.empty()) {
    forFights.erase(it);
  }
}

std::vector<uint32_t>& MagicEffectScripts::ListOf(uint32_t actorId,
                                                  uint32_t listId)
{
  return formLists[{ actorId, listId }];
}

void MagicEffectScripts::SendEvent(
  const std::shared_ptr<ActiveMagicEffectGameObject>& effect,
  const char* eventName)
{
  std::vector<VarValue> args;
  if (strcmp(eventName, "OnUpdate") != 0) {
    // OnEffectStart(Actor akTarget, Actor akCaster), and OnEffectFinish.
    const auto& target = worldState.LookupFormById(effect->GetTargetId());
    const auto& caster = worldState.LookupFormById(effect->GetCasterId());
    args = { target ? VarValue(target->ToGameObject()) : VarValue::None(),
             caster ? VarValue(caster->ToGameObject()) : VarValue::None() };
  }
  SendEvent(effect, eventName, args);
}

void MagicEffectScripts::SendEvent(
  const std::shared_ptr<ActiveMagicEffectGameObject>& effect,
  const char* eventName, const std::vector<VarValue>& args)
{
  auto& target = worldState.LookupFormById(effect->GetTargetId());
  auto& caster = worldState.LookupFormById(effect->GetCasterId());
  // THORNSWOOD (Thornswood #9919). Who the script takes for the person whose
  // game it is (Game.GetPlayer, and whose screen it tints): the target when
  // that is a person, or the person who cast it on a creature.
  auto person = target ? target->AsActor() : nullptr;
  if (const auto casterActor = caster ? caster->AsActor() : nullptr;
      casterActor && casterActor->IsCreatedAsPlayer() &&
      !(person && person->IsCreatedAsPlayer())) {
    person = casterActor;
  }
  worldState.SendScriptObjectEvent(effect, eventName, args, target.get(),
                                   person);
}
