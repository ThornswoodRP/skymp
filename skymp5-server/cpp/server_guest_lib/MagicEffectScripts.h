#pragma once
#include "libespm/Effects.h"
#include "papyrus-vm/VirtualMachine.h"
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

class WorldState;
class MpActor;

// THORNSWOOD (Thornswood #8191). A magic effect's own scripts on the server.
//
// A magic effect (MGEF) carries scripts that run on each ActiveMagicEffect,
// the effect as it is on one actor: OnEffectStart when it lands, the
// target's events while it lasts, OnEffectFinish when it ends. The server
// applies effects itself (MpActor::ApplyMagicEffect: potions, food, brews),
// but nothing ever made an ActiveMagicEffect, so none of these scripts ran.
// Skyrim.esm has 242 magic effects with scripts.
class ActiveMagicEffectGameObject : public IGameObject
{
public:
  ActiveMagicEffectGameObject(uint32_t targetId, uint32_t casterId,
                              uint32_t baseEffectId,
                              const espm::Effects::Effect& effect);

  const char* GetParentNativeScript() override { return "ActiveMagicEffect"; }
  bool EqualsByValue(const IGameObject& obj) const override;
  const char* GetStringID() override;

  uint32_t GetTargetId() const noexcept { return targetId; }
  uint32_t GetCasterId() const noexcept { return casterId; }
  uint32_t GetBaseEffectId() const noexcept { return baseEffectId; }
  float GetMagnitude() const noexcept { return magnitude; }
  float GetDuration() const noexcept { return duration; }
  bool IsFinished() const noexcept { return finished; }

protected:
  const std::vector<std::shared_ptr<ActivePexInstance>>&
  ListActivePexInstances() const override;
  void AddScript(std::shared_ptr<ActivePexInstance> script) noexcept override;

private:
  friend class MagicEffectScripts;

  const uint32_t targetId;
  const uint32_t casterId;
  const uint32_t baseEffectId;
  const float magnitude;
  const float duration;
  bool finished = false;
  std::optional<uint32_t> finishTimerId;
  std::vector<std::shared_ptr<ActivePexInstance>> scripts;
  std::string stringId;
};

class MagicEffectScripts
{
public:
  explicit MagicEffectScripts(WorldState& worldState);

  // The effect landed on target, cast by caster (null: target itself). If
  // its magic effect has scripts, they start now with OnEffectStart and
  // finish with OnEffectFinish when the effect's duration has passed, or
  // right away for an effect with no duration.
  void OnEffectApplied(MpActor& target, MpActor* caster,
                       const espm::Effects::Effect& effect);

  // ActiveMagicEffect.Dispel, and an effect whose time is up.
  void Finish(const std::shared_ptr<ActiveMagicEffectGameObject>& effect);

  // The scripted effects on this actor now: its events reach them too.
  std::vector<std::shared_ptr<ActiveMagicEffectGameObject>> EffectsOn(
    uint32_t targetId) const;

  std::shared_ptr<ActiveMagicEffectGameObject> Find(
    ActiveMagicEffectGameObject* effect) const;

  void RegisterForSingleUpdate(ActiveMagicEffectGameObject* effect,
                               double seconds);
  void UnregisterForUpdate(ActiveMagicEffectGameObject* effect);

private:
  void SendEvent(const std::shared_ptr<ActiveMagicEffectGameObject>& effect,
                 const char* eventName);

  WorldState& worldState;
  std::unordered_map<uint32_t,
                     std::vector<std::shared_ptr<ActiveMagicEffectGameObject>>>
    effectsByTarget;
  std::unordered_map<ActiveMagicEffectGameObject*, uint32_t> updateTimers;
};
