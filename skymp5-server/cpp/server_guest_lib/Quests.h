#pragma once
#include "QuestConditions.h"
#include "libespm/Loader.h"
#include "libespm/QUST.h"
#include "papyrus-vm/VirtualMachine.h"
#include "script_objects/EspmGameObject.h"
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

class WorldState;
class MpActor;
class Quests;
class QuestGameObject;

// The first script in this script's line of parents (the script, the one it
// extends, and so on) that the script storage doesn't have, or "": a
// script can be attached only when all of them are there.
std::string FindMissingScript(VirtualMachine& vm, const std::string& name);

// THORNSWOOD (Thornswood #8191). Quests and their aliases on the server.
//
// Before this, a quest was a record and nothing more: nothing ever started
// one, its own scripts, its stage fragments and its aliases' scripts were
// never attached to anything (MpObjectReference::InitScripts attached the
// scripts of placed references only), and Quest.GetStage answered 0 for
// every quest. Skyrim.esm alone has 974 quests with scripts, 330 of them
// start with the game. A quest is now one object per quest (a QuestGameObject
// a script's property, Game.GetForm and the quest natives all share), which
// starts, fills its aliases, runs its scripts and its stage fragments, and
// sends the events of a reference an alias holds to that alias's scripts.
//
// What is not done yet is said where it happens: an alias filled in a way
// the server can't fill (a created object, a location alias's reference, an
// event or conditions) is left empty, and a quest whose required alias is
// left empty does not start, as the game does it; the quest's state is not
// saved, so a restart starts the game's start-up quests again.

// A quest's alias: a ReferenceAlias or a LocationAlias. It holds the form id
// of what fills it, or nothing, and its own scripts.
class AliasGameObject : public IGameObject
{
public:
  AliasGameObject(QuestGameObject* quest, const espm::QUST::Alias& alias);

  const char* GetParentNativeScript() override;
  bool EqualsByValue(const IGameObject& obj) const override;
  const char* GetStringID() override;

  QuestGameObject* GetQuest() const noexcept { return quest; }
  int32_t GetId() const noexcept { return id; }
  const std::string& GetName() const noexcept { return name; }
  bool IsLocationAlias() const noexcept { return isLocationAlias; }
  bool IsOptional() const noexcept;

  // The form id of the reference or location in the alias, or 0.
  uint32_t GetFilledId() const noexcept { return filledId; }

  // ReferenceAlias.ForceRefTo, LocationAlias.ForceLocationTo and Clear.
  void ForceTo(uint32_t formId);
  void Clear();

  const espm::QUST::Alias& GetRecord() const noexcept { return record; }

protected:
  const std::vector<std::shared_ptr<ActivePexInstance>>&
  ListActivePexInstances() const override;
  void AddScript(std::shared_ptr<ActivePexInstance> script) noexcept override;

private:
  friend class QuestGameObject;

  QuestGameObject* const quest;
  const espm::QUST::Alias record;
  const int32_t id;
  const std::string name;
  const bool isLocationAlias;
  uint32_t filledId = 0;
  std::vector<std::shared_ptr<ActivePexInstance>> scripts;
  std::string stringId;
};

class QuestGameObject : public EspmGameObject
{
public:
  QuestGameObject(Quests& quests, const espm::LookupResult& record);

  const char* GetStringID() override;

  uint32_t GetFormId() const noexcept { return formId; }
  const std::string& GetEditorId() const noexcept { return editorId; }
  Quests& GetQuests() const noexcept { return quests; }

  bool IsRunning() const noexcept { return running; }
  bool IsCompleted() const noexcept { return completed; }
  int32_t GetCurrentStage() const noexcept { return currentStage; }
  bool IsStageDone(int32_t stage) const;

  // Quest.Start. Fills the aliases and starts the quest's scripts; false,
  // and the reason in the log, when a required alias can't be filled.
  // startedBy is the person a script that asked for it ran for, or null.
  bool Start(MpActor* startedBy);

  // Quest.Stop and Quest.Reset.
  void Stop();
  void Reset();

  // Quest.SetCurrentStageID (SetStage): starts the quest if it is not
  // running, marks the stage done, runs the fragment of each of its log
  // entries whose conditions hold (Thornswood #8376, QuestConditions) and
  // completes or stops the quest as the stage's and those entries' flags
  // say. False when the stage is not the quest's or is done already and the
  // quest does not repeat stages.
  bool SetStage(int32_t stage, MpActor* setBy);

  void CompleteQuest() noexcept { completed = true; }

  // The quest's alias with that id, filled or empty, or null.
  std::shared_ptr<AliasGameObject> GetAlias(int32_t aliasId) const;
  const std::vector<std::shared_ptr<AliasGameObject>>& GetAliases()
    const noexcept
  {
    return aliases;
  }

  bool IsStartGameEnabled() const noexcept;

  // A form id as the quest's plugin writes it, as the server knows it.
  uint32_t ToGlobalId(uint32_t rawId) const noexcept
  {
    return record.ToGlobalId(rawId);
  }

  // The value of a variable a script on the quest declares (a property's
  // is "::Name_var"), or nullopt when none of its scripts the server
  // attached has one by that name (Thornswood #8376, GetVMQuestVariable).
  std::optional<VarValue> GetScriptVariable(const std::string& name);

protected:
  const std::vector<std::shared_ptr<ActivePexInstance>>&
  ListActivePexInstances() const override;
  void AddScript(std::shared_ptr<ActivePexInstance> script) noexcept override;

private:
  // Why an alias can't be filled, or nullopt when it is.
  std::optional<std::string> Fill(AliasGameObject& alias);
  void AttachQuestScripts();
  void AttachAliasScripts(AliasGameObject& alias);
  void RunFragment(int32_t stage, int32_t logIndex, MpActor* actor);
  std::vector<std::string> ScriptNames(
    const std::vector<std::shared_ptr<ActivePexInstance>>& instances) const;

  Quests& quests;
  const uint32_t formId;
  std::string editorId;
  espm::QUST::Data data;
  std::vector<espm::QUST::QuestStage> stages;
  espm::QUST::Fragments fragments;
  std::vector<std::shared_ptr<AliasGameObject>> aliases;

  bool running = false;
  bool completed = false;
  bool scriptsAttached = false;
  int32_t currentStage = 0;
  std::set<int32_t> stagesDone;
  std::vector<std::shared_ptr<ActivePexInstance>> scripts;
  std::weak_ptr<QuestGameObject> self;
  std::string stringId;

  friend class Quests;
};

class Quests
{
public:
  explicit Quests(WorldState& worldState);

  WorldState& GetWorldState() const noexcept { return worldState; }

  // The one object of the quest with this form id, made the first time it
  // is asked for; null when the id is not a quest's.
  std::shared_ptr<QuestGameObject> Get(uint32_t questFormId);

  // Starts every quest whose record says it starts with the game. Done once,
  // when the server has its world.
  void StartGameEnabledQuests();

  // The aliases that hold this reference or location now.
  std::vector<std::shared_ptr<AliasGameObject>> AliasesHolding(
    uint32_t formId) const;

  // The placed actor of a unique actor base, or 0 (an alias's ALUA fill).
  uint32_t FindUniqueActorReference(uint32_t baseId);

  // Sends an event to a quest's or an alias's scripts (Thornswood #8191),
  // for the person eventActor (the policy's actor for the event's stack).
  void SendEvent(const std::shared_ptr<IGameObject>& object,
                 const char* eventName, const std::vector<VarValue>& args,
                 MpActor* eventActor);

  // What the log entries' conditions are answered with (Thornswood #8376).
  QuestConditions& GetConditions() noexcept { return conditions; }

  // RegisterForSingleUpdate and UnregisterForUpdate of a quest or an
  // alias: OnUpdate is sent to its scripts once the seconds have passed.
  void RegisterForSingleUpdate(const std::shared_ptr<IGameObject>& object,
                               double seconds);
  void UnregisterForUpdate(IGameObject* object);

private:
  friend class AliasGameObject;
  void OnFilled(AliasGameObject* alias, uint32_t oldId, uint32_t newId);

  WorldState& worldState;
  QuestConditions conditions;
  std::unordered_map<uint32_t, std::shared_ptr<QuestGameObject>> quests;
  std::unordered_map<uint32_t, std::vector<AliasGameObject*>> holders;
  std::optional<std::unordered_map<uint32_t, uint32_t>> uniqueActorRefs;
  std::unordered_map<IGameObject*, uint32_t> updateTimers;
  bool gameEnabledStarted = false;
};
