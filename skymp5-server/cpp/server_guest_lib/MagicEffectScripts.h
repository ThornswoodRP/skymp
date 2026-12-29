#pragma once
#include "SpellHolds.h"
#include "libespm/Effects.h"
#include "papyrus-vm/VirtualMachine.h"
#include <chrono>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <unordered_map>
#include <utility>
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
                              const espm::Effects::Effect& effect,
                              uint32_t spellId);

  const char* GetParentNativeScript() override { return "ActiveMagicEffect"; }
  bool EqualsByValue(const IGameObject& obj) const override;
  const char* GetStringID() override;

  uint32_t GetTargetId() const noexcept { return targetId; }
  uint32_t GetCasterId() const noexcept { return casterId; }
  uint32_t GetBaseEffectId() const noexcept { return baseEffectId; }
  // Thornswood #10588. The spell, scroll or enchantment it came with, or 0.
  uint32_t GetSpellId() const noexcept { return spellId; }
  float GetMagnitude() const noexcept { return magnitude; }
  float GetDuration() const noexcept { return duration; }
  bool IsFinished() const noexcept { return finished; }

  // THORNSWOOD (Thornswood #9919). Its script took a life, by damage or by
  // Kill, and the server refused the death (onDying). The effect is one
  // blow, so what it does after that asks for no second death.
  bool WasDeathRefused() const noexcept { return deathRefused; }
  void SetDeathRefused() noexcept { deathRefused = true; }

  // Thornswood #10588. Whether its script may ask to hold its target this way
  // (SpellHolds): once an effect, though Dazzling Flash asks twice a second.
  // The gamemode may have refused or shortened the first.
  bool AsksToHold(SpellHolds::Kind kind)
  {
    return !finished && askedToHold.insert(kind).second;
  }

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
  const uint32_t spellId;
  bool finished = false;
  bool deathRefused = false;
  std::set<SpellHolds::Kind> askedToHold;
  // The actor and the event's name in lower case.
  std::set<std::pair<uint32_t, std::string>> animationEvents;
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
  //
  // THORNSWOOD (Thornswood #9919). streamed: one more moment of a stream
  // (Frostbite). The effect that stream already has on the target lasts its
  // whole duration again from now, and no second one starts. An effect with
  // the flag to dispel effects by its keywords ends every scripted effect
  // on the target that shares one first, so two frost spells slow somebody
  // once.
  void OnEffectApplied(MpActor& target, MpActor* caster,
                       const espm::Effects::Effect& effect,
                       bool streamed = false, uint32_t spellId = 0);

  // Thornswood #9889. Whether the server has every function the effect's
  // scripts call. One it lacks is skipped with an error while the rest of
  // the script goes on, so an effect that takes something and gives it back
  // could do only half. The log says once which functions are missing. Asked
  // before a spell's effect lands (ActionListener::OnSpellHit).
  bool CanRunWhole(uint32_t effectId);

  // Thornswood #9889. The effects a death ends, as the game's does: every
  // one on the actor whose magic effect lacks No Death Dispel. Called once
  // the actor's death events have reached them.
  void EndOnDeath(uint32_t targetId);

  // ActiveMagicEffect.Dispel, and an effect whose time is up.
  void Finish(const std::shared_ptr<ActiveMagicEffectGameObject>& effect);

  // The scripted effects on this actor now: its events reach them too.
  std::vector<std::shared_ptr<ActiveMagicEffectGameObject>> EffectsOn(
    uint32_t targetId) const;

  std::shared_ptr<ActiveMagicEffectGameObject> Find(
    ActiveMagicEffectGameObject* effect) const;

  void RegisterForSingleUpdate(ActiveMagicEffectGameObject* effect,
                               double seconds);
  // THORNSWOOD (Thornswood #9664). RegisterForUpdate: OnUpdate every that
  // many seconds until UnregisterForUpdate or the effect ends, in place of the
  // one waiting before it.
  void RegisterForUpdate(ActiveMagicEffectGameObject* effect, double seconds);
  void UnregisterForUpdate(ActiveMagicEffectGameObject* effect);

  // Thornswood #10588. RegisterForAnimationEvent: Enfeeble hears every swing
  // of whoever it is on.
  void RegisterForAnimationEvent(ActiveMagicEffectGameObject* effect,
                                 uint32_t senderId, const std::string& event);
  void UnregisterForAnimationEvent(ActiveMagicEffectGameObject* effect,
                                   uint32_t senderId,
                                   const std::string& event);
  // An actor's game played it: the effects on that actor which asked for it
  // hear it (OnAnimationEvent).
  void OnAnimationEvent(uint32_t senderId, const char* event);

  // Thornswood #10588. Ocato's Spell Trigger: an effect that does its work
  // only in a fight (SpellLanding::WithoutFight) is there for as long as its
  // spell lasts, and does it each time a fight of its target's begins.
  void KeepForFights(uint32_t actorId, uint32_t spellId,
                     const espm::Effects::Effect& effect);
  void OnFightBegins(uint32_t actorId);
  // spellId 0: those of every spell.
  void ForgetForFights(uint32_t actorId, uint32_t spellId = 0);

  // Thornswood #10588. What an effect's scripts put in a form list. The
  // record is one for the whole server, where each game had its own: a spell
  // kept for one person's Ocato's Spell Trigger would have been everybody's.
  // So it is kept by the actor the effect is on, newest first, while the
  // server runs.
  std::vector<uint32_t>& ListOf(uint32_t actorId, uint32_t listId);

private:
  struct ForFights
  {
    uint32_t spellId = 0;
    espm::Effects::Effect effect;
    std::chrono::system_clock::time_point until{};
  };
  std::unordered_map<uint32_t, std::vector<ForFights>> forFights;
  std::map<std::pair<uint32_t, uint32_t>, std::vector<uint32_t>> formLists;
  void ArmFinish(const std::shared_ptr<ActiveMagicEffectGameObject>& effect,
                 uint32_t seconds);
  void SendEvent(const std::shared_ptr<ActiveMagicEffectGameObject>& effect,
                 const char* eventName);
  void SendEvent(const std::shared_ptr<ActiveMagicEffectGameObject>& effect,
                 const char* eventName,
                 const std::vector<VarValue>& arguments);

  WorldState& worldState;
  std::unordered_map<uint32_t,
                     std::vector<std::shared_ptr<ActiveMagicEffectGameObject>>>
    effectsByTarget;
  void RegisterUpdate(ActiveMagicEffectGameObject* effect, double seconds,
                      bool repeats);
  void ArmUpdate(const std::shared_ptr<ActiveMagicEffectGameObject>& effect,
                 int64_t waitMs, int64_t intervalMs);
  std::unordered_map<ActiveMagicEffectGameObject*, uint32_t> updateTimers;
  // By magic effect: CanRunWhole's answer, which no running server changes.
  std::unordered_map<uint32_t, bool> runsWhole;
};
