#pragma once
#include "Inventory.h"
#include "Quest.h"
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
class QuestAliasWorld;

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
// An alias is filled the way the game fills it (Thornswood #8375, below in
// QuestGameObject::Fill); a quest whose required alias is left empty does
// not start, as the game does it, and the log says which alias and why.
//
// A quest's state (running, completed, its stage, the stages it has done and
// what fills its aliases) is saved each time it changes and taken back when
// the server starts its world (Quest.h, Thornswood #8377), so a restart
// neither starts the start-up quests again nor stops the quests scripts
// started.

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
  bool HasFlag(uint32_t flag) const noexcept;

  // The form id of the reference or location in the alias, or 0.
  uint32_t GetFilledId() const noexcept { return filledId; }

  // ReferenceAlias.ForceRefTo, LocationAlias.ForceLocationTo and Clear.
  // Saved with the quest's state.
  void ForceTo(uint32_t formId);
  void Clear();

  const espm::QUST::Alias& GetRecord() const noexcept { return record; }

protected:
  const std::vector<std::shared_ptr<ActivePexInstance>>&
  ListActivePexInstances() const override;
  void AddScript(std::shared_ptr<ActivePexInstance> script) noexcept override;

private:
  friend class QuestGameObject;

  // What fills the alias, with the quests' list of holders kept, and nothing
  // saved: the quest saves its state once its own change is whole.
  void SetFilled(uint32_t formId);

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
  // A quest that was running when the server last stopped is running
  // already; its scripts are started by Resume.
  bool Start(MpActor* startedBy);

  // Starts the scripts of a quest whose saved state says it was running
  // when the server last stopped, with its aliases as they were saved. Its
  // scripts and its aliases' take back the variables, states and single
  // updates they had (Thornswood #8402) and get no OnInit; one with none
  // saved is new and gets OnInit. Its start-up stage and the fragments of
  // its done stages do not run again, as they ran before the restart. Does
  // nothing for any other quest.
  void Resume();

  // The quest's state as it is saved (Quest.h).
  QuestState GetState() const;

  // Quest.Stop and Quest.Reset.
  void Stop();
  void Reset();

  // THORNSWOOD (Thornswood #10116). The first half of putting the quest back
  // with its dungeon (WorldState::PutRoomsBack): stops it, as if it had never
  // run. An item it created goes with it when it lies in one of these rooms
  // or in something there, and so does an actor it created, wherever it
  // walked: the next start creates its own. What a person carries, or took
  // elsewhere, is theirs.
  void PutBack(const std::set<uint32_t>& rooms);

  // Quest.SetCurrentStageID (SetStage): starts the quest if it is not
  // running, marks the stage done, runs the fragment of each of its log
  // entries whose conditions hold (Thornswood #8376, QuestConditions) and
  // completes or stops the quest as the stage's and those entries' flags
  // say. False when the stage is not the quest's or is done already and the
  // quest does not repeat stages.
  bool SetStage(int32_t stage, MpActor* setBy);

  void CompleteQuest();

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
  // Takes back a saved state, before the quest's scripts are attached.
  void ApplySaved(const QuestState& state);
  void Save();

  // Why an alias can't be filled, or nullopt when it is (Thornswood #8375).
  // startedBy is the person the quest starts for, or null.
  std::optional<std::string> Fill(AliasGameObject& alias, MpActor* startedBy);
  std::optional<std::string> FillExternal(AliasGameObject& alias);
  std::optional<std::string> FillCreated(AliasGameObject& alias);
  // A start that fails takes back what it created (FillCreated): the game
  // deletes the references a quest that did not start made.
  void DeleteCreated();
  void DeleteMade(uint32_t madeId, const char* why);
  // Fills the alias with the first candidate (the nearest to startedBy when
  // the alias says Closest) its conditions hold for and it may take.
  std::optional<std::string> FillFirstMatch(
    AliasGameObject& alias, const std::vector<uint32_t>& candidates,
    MpActor* startedBy, const std::string& whatWasSearched);
  // Whether a found reference or location may go in the alias: the game's
  // reuse, reservation, disabled and dead rules for a search.
  bool MayTake(AliasGameObject& alias, uint32_t id);
  void Put(AliasGameObject& alias, uint32_t id);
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
  // The references this start has created so far (FillCreated).
  std::vector<uint32_t> created;

  bool running = false;
  bool completed = false;
  bool scriptsAttached = false;
  // Running by its saved state, with its scripts not attached yet.
  bool resumePending = false;
  int32_t currentStage = 0;
  std::set<int32_t> stagesDone;
  std::vector<std::shared_ptr<ActivePexInstance>> scripts;
  std::weak_ptr<QuestGameObject> self;
  std::string stringId;

  // THORNSWOOD (Thornswood #8402). The quest's own scripts and its aliases'
  // as saved before a restart (QuestState::scripts, aliasScripts), given to
  // them when they are attached. An alias's are its run's: a new start
  // drops them.
  std::optional<SavedScripts> savedScripts;
  std::map<int32_t, SavedScripts> savedAliasScripts;
  // The state last saved, so a save is made only when it changed.
  mutable std::optional<QuestState> lastSaved;

  friend class Quests;
  friend class AliasGameObject;
};

class Quests
{
public:
  explicit Quests(WorldState& worldState);
  ~Quests();

  WorldState& GetWorldState() const noexcept { return worldState; }

  // The one object of the quest with this form id, made the first time it
  // is asked for; null when the id is not a quest's.
  std::shared_ptr<QuestGameObject> Get(uint32_t questFormId);

  // Done once, when the server has loaded its world and the saved quest
  // states with it: resumes every quest whose saved state says it was
  // running, and starts every quest whose record says it starts with the
  // game and that has no saved state.
  void StartQuests();

  // A quest's saved state, read from the save storage (WorldState::
  // LoadChangeForm). Taken back when the quest is first asked for.
  void LoadSaved(uint32_t questFormId, const QuestState& state);

  // See WorldState::LetGoOfReusedItemIds. Out in the next release.
  void LetGoOfReusedItemIds();

  // Queues the quest's state for the next save batch.
  void Save(const QuestGameObject& quest);

  // The aliases that hold this reference or location now.
  std::vector<std::shared_ptr<AliasGameObject>> AliasesHolding(
    uint32_t formId) const;

  // THORNSWOOD (Thornswood #8424). Whether a running quest's alias with the
  // Quest Object flag holds this reference: the game then refuses to drop
  // it, sell it or put it in a container. A script still moves it.
  bool IsQuestObject(uint32_t formId) const;
  // Whether any item of these with its own reference is one.
  bool HasQuestObject(const std::vector<Inventory::Entry>& items) const;

  // The placed actor of a unique actor base, or 0 (an alias's ALUA fill).
  uint32_t FindUniqueActorReference(uint32_t baseId);

  // What alias fills read from the plugins (Thornswood #8375).
  QuestAliasWorld& GetAliasWorld();

  // The alias of a running quest that reserves this reference or location
  // ("Reserves Reference/Location"), or null.
  AliasGameObject* ReservedBy(uint32_t id) const;

  // Sends an event to a quest's or an alias's scripts (Thornswood #8191),
  // for the person eventActor (the policy's actor for the event's stack).
  void SendEvent(const std::shared_ptr<IGameObject>& object,
                 const char* eventName, const std::vector<VarValue>& args,
                 MpActor* eventActor);

  // What the log entries' conditions are answered with (Thornswood #8376).
  QuestConditions& GetConditions() noexcept { return conditions; }

  // RegisterForSingleUpdate and UnregisterForUpdate of a quest or an
  // alias: OnUpdate is sent to its scripts once the seconds have passed.
  // Saved with the quest (Thornswood #8402), so it still comes after a
  // restart.
  void RegisterForSingleUpdate(const std::shared_ptr<IGameObject>& object,
                               double seconds);
  // THORNSWOOD (Thornswood #9664). RegisterForUpdate: OnUpdate every that
  // many seconds until UnregisterForUpdate or the quest stops, in place of
  // the one waiting before it. Saved as the single one is.
  void RegisterForUpdate(const std::shared_ptr<IGameObject>& object,
                         double seconds);
  void UnregisterForUpdate(IGameObject* object);

  // THORNSWOOD (Thornswood #8402). Saves the quest of this quest or alias
  // when its scripts' variables, states or updates changed since it was last
  // saved; nothing for any other object. The world calls it after each
  // event and call it gives a script object, and SaveAllScriptsIfChanged for
  // every quest before it stops.
  void SaveScriptsIfChanged(IGameObject* object);
  void SaveAllScriptsIfChanged();

private:
  friend class AliasGameObject;
  friend class QuestGameObject;
  void OnFilled(AliasGameObject* alias, uint32_t oldId, uint32_t newId);

  // Thornswood #8402. The quest a quest or alias is of, or null.
  static QuestGameObject* OwnerQuest(IGameObject* object);
  struct UpdateTimer
  {
    uint32_t timerId = 0;
    // Thornswood #8402, #9664: SavedScripts::updateDue and updateInterval.
    int64_t dueMs = 0;
    int64_t intervalMs = 0;
  };
  // The update the object waits on, all 0 for none.
  UpdateTimer GetUpdate(const IGameObject* object) const;
  int64_t TimerNowMs() const;
  void RegisterUpdate(const std::shared_ptr<IGameObject>& object,
                      double seconds, bool repeats);
  void ArmUpdate(const std::shared_ptr<IGameObject>& object, int64_t dueMs,
                 int64_t intervalMs);

  void Reserve(AliasGameObject* alias, uint32_t id);
  void ReleaseReservations(QuestGameObject* quest);

  WorldState& worldState;
  std::unique_ptr<QuestAliasWorld> aliasWorld;
  std::unordered_map<uint32_t, AliasGameObject*> reservations;
  QuestConditions conditions;
  std::unordered_map<uint32_t, std::shared_ptr<QuestGameObject>> quests;
  std::unordered_map<uint32_t, std::vector<AliasGameObject*>> holders;
  std::optional<std::unordered_map<uint32_t, uint32_t>> uniqueActorRefs;
  std::unordered_map<IGameObject*, UpdateTimer> updateTimers;
  std::map<uint32_t, QuestState> savedStates;
  bool questsStarted = false;
};
