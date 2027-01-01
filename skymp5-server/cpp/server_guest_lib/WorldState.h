#pragma once
#include "ConditionsEvaluator.h" // ConditionsEvaluatorSettings
#include "AttackTimings.h"
#include "EnableParents.h"
#include "EquipmentBaseOverrides.h"
#include "FormIndex.h"
#include "GameClock.h"
#include "Grid.h"
#include "GridElement.h"
#include "RuntimeCrafting.h"
class MerchantTransferController;
#include "MpChangeForms.h"
#include "MpForm.h"
#include "MpObjectReference.h"
#include "NiPoint3.h"
#include "PartOneListener.h"
#include "ScriptAddedForms.h"
#include "SpellcastingRobes.h"
#include "condition_functions/ConditionFunctionMap.h"
#include "libespm/Loader.h"
#include "papyrus-vm/VirtualMachine.h"
#include "script_objects/MpFormGameObject.h"
#include <MakeID.h>
#include <Timer.h>
#include <algorithm>
#include <chrono>
#include <functional>
#include <list>
#include <map>
#include <memory>
#include <optional>
#include <spdlog/spdlog.h>
#include <sstream>
#include <unordered_map>
#include <utility>
#include <vector>

#ifdef AddForm
#  undef AddForm
#endif

class MpActor;
class FormCallbacks;
class MpChangeForm;
namespace Viet {
template <typename T, typename FormDescType, typename FilterType>
class ISaveStorage;
}
class IScriptStorage;
class GameModeEvent;
class Quests;
class MagicEffectScripts;
class GlobalVariables;

class WorldState
{
  friend class MpObjectReference;
  friend class MpActor;

public:
  using FormCallbacksFactory = std::function<FormCallbacks()>;

  struct NpcSettingsEntry
  {
    bool spawnInInterior = false;
    bool spawnInExterior = false;
    bool overriden = false;
  };

public:
  WorldState();
  ~WorldState();
  WorldState(const WorldState&) = delete;
  WorldState& operator=(const WorldState&) = delete;

  void Clear();

  const std::chrono::steady_clock::time_point& GetStartPoint() const;

  void AttachEspm(espm::Loader* espm,
                  const FormCallbacksFactory& formCallbacksFactory);
  void AttachSaveStorage(
    std::shared_ptr<
      Viet::ISaveStorage<MpChangeForm, FormDesc, std::vector<FormDesc>>>
      saveStorage);
  void AttachScriptStorage(std::shared_ptr<IScriptStorage> scriptStorage);

  void AddForm(std::unique_ptr<MpForm> form, uint32_t formId,
               bool skipChecks = false,
               const MpChangeForm* optionalChangeFormToApply = nullptr);

  uint32_t FindFurniturePlacement(uint32_t baseId,
                                  const std::string& marker) const;

  uint32_t FindFerryDeck(uint32_t baseId, const std::string& marker) const;
  void CleanupFerryDecks(const std::string& markerPrefix);

  void LoadChangeForm(const MpChangeForm& changeForm,
                      const FormCallbacks& callbacks);

  void Tick();
  // Call before dispatching gameplay in tick entry points above WorldState.
  // A storage callback must not recursively process packets or timers.
  void EnsureTickAllowed() const;
  // Observed save-pump failure, retained for this world's lifetime. This query
  // is thread-safe; it does not make world mutation or pumping thread-safe.
  bool HasSaveStorageFailure() const noexcept;

  struct SaveCompletionResult
  {
    enum class Phase { WritesCompleted };
    Phase phase;
    bool supportsDurableUpsert;
    // THORNSWOOD (Thornswood #10764): what the stop had to write and how
    // long its batches took, in the words the server log says it.
    std::string saves;
  };
  // Terminal owner-thread drain of accepted saves only. The caller excludes
  // mutation producers and never resumes gameplay afterward. This does not
  // certify durable persistence, a stopped process or restoration completeness.
  SaveCompletionResult CompleteSavesForShutdown(uint32_t timeoutMs);

  void RequestReloot(MpObjectReference& ref,
                     std::chrono::system_clock::duration time);

  void RequestSave(MpObjectReference& ref);
  // Stages a complete snapshot before a caller's nonthrowing live commit.
  // False means saving is suspended or the reference is no longer registered.
  bool RequestPreparedSave(MpObjectReference& ref, MpChangeForm&& snapshot);
  // THORNSWOOD (Thornswood #5814). Stages every snapshot, each of a different
  // reference, or none of them: everything that can fail (each reference
  // still registered, each queue entry made) happens before the first one is
  // queued, and queuing them cannot fail. They go to storage in the same
  // save batch. False, with nothing queued, where RequestPreparedSave would
  // say false for any one of them. Throws, with nothing queued, when two
  // snapshots are for the same reference.
  bool RequestPreparedSavesTogether(
    std::vector<std::pair<MpObjectReference*, MpChangeForm>>&& prepared);
  // THORNSWOOD (Thornswood #8377). Queues a quest's state (a QUST change
  // form, Quest.h) for the next save batch, replacing what that quest had
  // queued. Not suspended while forms load: a quest's change is its own,
  // never the echo of a change form being applied. Throws when the snapshot
  // is not a quest's.
  void RequestQuestSave(MpChangeForm&& snapshot);
  std::string GetSavedInventoryReceipt(MpObjectReference& ref);
  MerchantTransferController& GetMerchantTransfers();
  bool HasEspmFile(std::string_view filename) const noexcept;
  // What everybody may cast in: the robes the plugins make, less the members'
  // own clothes below. Null when the server does not run Thornswood.
  const std::vector<uint32_t>* GetSpellcastingRobes() const;
  // THORNSWOOD (Thornswood #10547). The clothes only a faction's members may
  // cast in, whole. They are no robe to anybody else, whatever their record
  // is named. True when that changed what everybody may cast in.
  bool SetMemberRobes(std::vector<uint32_t> formIds);
  // The members' clothes that are a robe for one character. Not saved: the
  // gamemode says it again after a restart. True when it changed.
  bool SetOwnRobes(uint32_t actorFormId, std::vector<uint32_t> formIds);
  SpellcastingRobes::RobesFor GetSpellcastingRobesFor(
    uint32_t actorFormId) const;
  // The same as its own game is told it: [[local id, plugin], ...], or
  // nothing when the server does not run Thornswood.
  std::optional<std::string> GetSpellcastingRobesDump(
    uint32_t actorFormId) const;
  // THORNSWOOD (Thornswood #9063). The float game setting (GMST) named
  // editorId, case ignored, as the load order sets it: the last plugin that
  // has it wins, as in the game. gameDefault, the value the game itself
  // starts with, when no plugin has it (Skyrim.esm leaves fArmorRatingPCBase,
  // fPlayerMaxResistance, the bash minimums and most difficulty multipliers
  // to the game).
  float GetGameSetting(std::string_view editorId, float gameDefault) const;

  // THORNSWOOD (Thornswood #8190). How the members of a faction take those of
  // others, as its record in the load order says: the other faction's id and
  // 0 Neutral, 1 Enemy, 2 Ally or 3 Friend. NPC combat and the scripts' own
  // Actor.GetFactionReaction both read it here.
  std::vector<std::pair<uint32_t, int32_t>> GetFactionReactions(
    uint32_t factionId);
  // What the relationship record (RELA) of two NPC base forms says, whichever
  // of them it names first: from 4 Lover to -4 Archnemesis, and 0 when no
  // record names the two.
  int32_t GetRelationshipRank(uint32_t baseId, uint32_t otherBaseId) const;

  template <typename T>
  Viet::Promise<Viet::Void> SetTimer(T&& duration,
                                     uint32_t* outTimerId = nullptr)
  {
    return timerRegular.SetTimer(std::forward<T>(duration), outTimerId);
  }

  template <typename T>
  Viet::Promise<Viet::Void> SetEffectTimer(T&& duration,
                                           uint32_t* outTimerId = nullptr)
  {
    return timerEffects.SetTimer(std::forward<T>(duration), outTimerId);
  }

  bool RemoveTimer(uint32_t timerId);
  Viet::Promise<Viet::Void> SetTimer(
    std::reference_wrapper<const std::chrono::system_clock::time_point>
      wrapper);
  Viet::Promise<Viet::Void> SetEffectTimer(
    std::reference_wrapper<const std::chrono::system_clock::time_point>
      wrapper);
  bool RemoveEffectTimer(uint32_t timerId);

  // Loads a requested form, likely resulting in whole chunk
  // loading if not yet loaded
  const std::shared_ptr<MpForm>& LookupFormById(
    uint32_t formId, std::stringstream* optionalOutTrace = nullptr);

  // THORNSWOOD (Thornswood #8917). LookupFormById for a script that names the
  // reference: a property, a link, an alias, Game.GetForm. Scripts name
  // markers, walls, beams and sounds, whose base types the server leaves out
  // of a cell, and for those this makes the one that was asked for. Only for
  // ids that come from the plugins or from a script: an id a person's game
  // sent goes through LookupFormById, so nobody can fill the world with
  // statics.
  const std::shared_ptr<MpForm>& LookupFormForScript(
    uint32_t formId, std::stringstream* optionalOutTrace = nullptr);

  // THORNSWOOD (Thornswood #8917). A plugin's reference went on or off: what
  // follows it as its enable parent goes with it.
  void OnReferenceSwitched(MpObjectReference& refr);

  // Everybody whose game must be told that this reference went on or off:
  // who is near it and, when others follow it as their enable parent, who is
  // in a cell or world where it or one of them stands.
  std::vector<MpActor*> GetPeopleToTellOfSwitch(MpObjectReference& refr);

  // A person arrived in this cell or world: their game, which starts from the
  // plugins, is told how the enable parents switched since then stand.
  void TellSwitchedEnableParents(MpActor& person, uint32_t cellOrWorld);

  // THORNSWOOD (Thornswood #9953). The last person near this reference has
  // gone. Its scripts hear OnCellDetach at the next tick, not here: a script
  // may move references while the grid is being gone through, and somebody
  // who changes character or comes straight back has not left.
  void DetachWhenNobodyNear(uint32_t formId);

  // THORNSWOOD (Thornswood #8994). Puts every placed thing in these cells or
  // worlds that a script changed back to how the plugins place it, as the
  // game does when a cell resets: its scripts start over, a lever, a pillar
  // or a gate stands in its first pose, what a script switched on or off is
  // as placed, and what was broken (an oil pool, a lamp, a web) is whole.
  // Each then hears OnInit and OnReset. Actors, containers' contents, locks,
  // what the gamemode switched and a broken thing with a reloot time of its
  // own are left as they are.
  // Answers how many were put back. Throws, with nothing changed, while
  // somebody is near one of them: their game would go on showing the old one.
  // The quests named go back with them (Thornswood #10116): what a dungeon's
  // own quest remembers is as much its state as a lever is, and its things'
  // scripts ask it. Each is as if it had never run before those scripts start
  // over, and one that starts with the game starts once they have.
  size_t PutRoomsBack(const std::vector<uint32_t>& cellsOrWorlds,
                      const std::vector<uint32_t>& questIds = {});

  // Whether the plugins place the reference switched off: by its own flag, or
  // behind an enable parent that is (Thornswood #9964).
  bool IsPlacedDisabled(uint32_t formId) const;

  // Whether a plugin's reference is off now, made by the server or not: as it
  // stands, else as its enable parent has it, else as it was saved, else as
  // the plugins place it (Thornswood #9964).
  bool IsDisabledNow(uint32_t formId) const;

  // Whether it follows an enable parent. The game never switches one of
  // those by itself (Thornswood #9964).
  bool HasEnableParent(uint32_t formId) const;

  // No loading
  MpForm* LookupFormByIdx(int idx);

  // THORNSWOOD PATCH (Thornswood #1277). Clears refrByIdxUnreliable at this
  // reference's index if the entry is this reference.
  void ForgetRefrByIdx(MpObjectReference* refr);

  // No loading version of LookupFormById
  const std::shared_ptr<MpForm>& LookupFormByIdNoLoad(uint32_t formId);

  // THORNSWOOD (Thornswood #9062). The saved change form of a plugin's
  // reference that has not been made yet (it is applied when the reference
  // is loaded), or null. Read without loading the reference.
  const MpChangeForm* FindDeferredChangeForm(uint32_t formId) const;

  // eventActor (Thornswood #8192): the person the event happens for when
  // its arguments don't name one. The event also reaches the scripts of the
  // quest aliases that hold the form (Thornswood #8191).
  void SendPapyrusEvent(MpForm* form, const char* eventName,
                        const VarValue* arguments, size_t argumentsCount,
                        MpActor* eventActor = nullptr);

  // THORNSWOOD (Thornswood #8191). An event to a script object that is not
  // a form (a quest, an alias, a magic effect), with the policy told who it
  // happens for: form is the form whose event it echoes, or null.
  void SendScriptObjectEvent(const std::shared_ptr<IGameObject>& object,
                             const char* eventName,
                             const std::vector<VarValue>& arguments,
                             MpForm* form, MpActor* eventActor);

  // THORNSWOOD (Thornswood #8191). Calls a function of a script object's
  // scripts on a stack of its own whose actor is actor: a quest's stage
  // fragment, run for the person whose script set the stage.
  VarValue CallScriptObjectMethod(IGameObject* object, const char* methodName,
                                  std::vector<VarValue>& arguments,
                                  MpActor* actor);

  // THORNSWOOD (Thornswood #8191). The server's quests, and the scripts of
  // the magic effects on its actors. Need espm.
  Quests& GetQuests();
  MagicEffectScripts& GetMagicEffectScripts();

  // THORNSWOOD (Thornswood #8404). Where each item with its own reference
  // (Inventory::Entry::reference) is: the form whose inventory holds it, or
  // 0 while it lies in the world. Kept as inventories change
  // (MpObjectReference::NoteGainedItems, NoteLostItems) and read back from
  // every saved inventory as the world loads. nullopt for an id that is no
  // such item.
  void SetItemHolder(uint32_t itemRefId, uint32_t holderId);
  std::optional<uint32_t> GetItemHolder(uint32_t itemRefId) const;
  void ForgetItemHolder(uint32_t itemRefId);
  // THORNSWOOD (Thornswood #10116). ONCE, after the saved world is read: an
  // item an inventory holds as its own reference, whose reference a restart
  // left out, is an ordinary item from now on, and a quest's alias lets go of
  // it. Its id may be anybody's by now. Out in the next release.
  void LetGoOfReusedItemIds();

  // THORNSWOOD (Thornswood #8376). The game's global variables, which
  // scripts and conditions share. Needs espm.
  GlobalVariables& GetGlobalVariables();
  GameClock::RealmClock gameClock;

  // THORNSWOOD (Thornswood #8376). How many actors of this base are dead:
  // the ones loaded, and the placed ones not loaded by their saved state, or
  // with none by their record. The condition GetDeadCount.
  uint32_t CountDeadActorsOfBase(uint32_t baseId);

  // The actor the policy gives a script's stack, without its warning.
  MpActor* FindDefaultActor(int32_t stackId) const;

  const std::set<MpObjectReference*>& GetNeighborsByPosition(
    uint32_t cellOrWorld, int16_t cellX, int16_t cellY);
  const std::set<MpObjectReference*>& GetLoadedNeighborsByPosition(
    uint32_t cellOrWorld, int16_t cellX, int16_t cellY);

  std::shared_ptr<std::vector<uint32_t>> GetAllForms(uint32_t modIndex);
  size_t GetLoadedFormCount() const { return forms.size(); }

  struct NpcLoadBatch
  {
    size_t nextCursor;
    size_t total;
    std::vector<uint32_t> actorIds;
  };

  // Cursor counts winning placed ACHR records in ascending global-ID order,
  // including candidates refused by the existing NPC policy. No new actors
  // are placed and no neighbouring chunks are recursively discovered.
  NpcLoadBatch LoadNpcBatch(size_t cursor, size_t limit);

  // Thornswood #8375. While one lives, a reference loaded to be looked at
  // does not load the nine chunks around it, as LoadNpcBatch does not: a
  // quest alias fill reads references that nobody is near. They keep their
  // subscriptions to what is loaded already, and the chunks load when
  // somebody comes near, as they do for any reference.
  class ChunkDiscoveryDeferral
  {
  public:
    explicit ChunkDiscoveryDeferral(WorldState& worldState);
    ~ChunkDiscoveryDeferral();
    ChunkDiscoveryDeferral(const ChunkDiscoveryDeferral&) = delete;
    ChunkDiscoveryDeferral& operator=(const ChunkDiscoveryDeferral&) = delete;

  private:
    bool& inProgress;
    const bool previous;
  };
  size_t PrepareNpcLoad();
  void SetNpcPlacementExclusions(const std::vector<uint32_t>& ids);

  // THORNSWOOD (Thornswood #8886). Placed actors the gamemode keeps, which
  // its last plugin switches off (Initially Disabled) so that no person's
  // own game draws or runs the plugin's copy before the server's copy takes
  // that reference over. The server makes these as if the flag were not
  // there; every other initially disabled reference is still never made.
  // The whole list is checked before it replaces the last one.
  void SetServerMadeNpcPlacements(const std::vector<uint32_t>& ids);
  std::vector<uint32_t> GetLoadedNpcIds() const;

  // See LookupFormById comment
  template <class F>
  F& GetFormAt(uint32_t formId)
  {
    const std::shared_ptr<MpForm>& form = LookupFormById(formId);
    if (!form) {
      throw std::runtime_error(
        fmt::format("Form with id {:#x} doesn't exist", formId));
    }

    F* typedForm = nullptr;

    if constexpr (std::is_same_v<F, MpActor>) {
      typedForm = form->AsActor();
    } else if constexpr (std::is_same_v<F, MpObjectReference>) {
      typedForm = form->AsObjectReference();
    } else {
      typedForm = dynamic_cast<F*>(form.get());
    }

    if (!typedForm) {
      if constexpr (std::is_same_v<F, MpActor>) {
        if (auto ref = std::dynamic_pointer_cast<MpObjectReference>(form)) {
          auto pos = ref->GetPos();
          spdlog::warn(
            "Specified Form is ObjectReference, but we tried to treat it as "
            "Actor, likely because of a client bug. formId={:#x}, "
            "baseId={:#x}, pos is {:.2f} {:.2f} {:.2f} at {}",
            formId, ref->GetBaseId(), pos.x, pos.y, pos.z,
            ref->GetCellOrWorld().ToString());
        }
      }
      throw std::runtime_error(
        fmt::format("Form with id {:#x} is not {} (actually it is {})", formId,
                    F::Type(), MpForm::GetFormType(&*form)));
    }

    return *typedForm;
  };

  template <class FormType = MpForm>
  void DestroyForm(uint32_t formId,
                   std::shared_ptr<FormType>* outDestroyedForm = nullptr)
  {
    auto it = forms.find(formId);
    if (it == forms.end()) {
      throw std::runtime_error(
        static_cast<const std::stringstream&>(std::stringstream()
                                              << "Form with id " << std::hex
                                              << formId << " doesn't exist")
          .str());
    }

    auto& form = it->second;
    if (!dynamic_cast<FormType*>(form.get())) {
      std::stringstream s;
      s << "Expected form " << std::hex << formId << " to be "
        << MpForm::GetFormType<FormType>() << ", but got "
        << MpForm::GetFormType(form.get());
      throw std::runtime_error(s.str());
    }

    if (outDestroyedForm)
      *outDestroyedForm = std::dynamic_pointer_cast<FormType>(it->second);

    it->second->BeforeDestroy();
    if (auto ref = it->second->AsObjectReference()) {
      ForgetInventoryReceipt(*ref);
    }

    // THORNSWOOD PATCH (Thornswood #1277): the lookup-by-index entry goes
    // with the form, so LookupFormByIdx never reads through a freed pointer.
    if (auto ref = it->second->AsObjectReference()) {
      ForgetRefrByIdx(ref);
    }

    if (auto formIndex = dynamic_cast<FormIndex*>(form.get())) {
      if (formIdxManager && !formIdxManager->DestroyID(formIndex->idx))
        throw std::runtime_error("DestroyID failed");
    }

    forms.erase(it);
    ForgetAllFormsOf(formId);
  };

  espm::Loader& GetEspm() const;
  bool HasEspm() const;
  bool IsLoadedRace(uint32_t raceId) const;
  espm::CompressedFieldsCache& GetEspmCache();
  // THORNSWOOD (Thornswood #8935). The bottom of the world at pos in
  // cellOrWorld (WorldGround.h): nothing without plugins or ground there.
  std::optional<float> LowestGround(uint32_t cellOrWorld,
                                    const NiPoint3& pos);
  // Reads that ground from the plugins now instead of on the first question.
  void ReadWorldGround();
  std::optional<float> WaterDepth(uint32_t cellOrWorld, const NiPoint3& pos);
  IScriptStorage* GetScriptStorage() const;
  // THORNSWOOD (Thornswood #9060). True the first time this world is asked
  // about a script the script storage does not have, by name, case blind;
  // false every time after. A reference asks on every load, so the warning
  // that names a missing script is said once per name, not once per load.
  bool FirstAskForMissingScript(const std::string& scriptName);
  VirtualMachine& GetPapyrusVm();
  const std::set<uint32_t>& GetActorsByProfileId(int32_t profileId) const;
  const std::set<uint32_t>& GetActorsByPrivateIndexedProperty(
    const std::string& privateIndexedPropertyMapKey) const;
  // Designer projection uses a UUID index that can outlive deleted forms.
  // Resolve only the actual current dynamic object for each matching entry.
  std::vector<uint32_t> FindCellDesignObjects(const std::string& uuidJson);
  std::string MakePrivateIndexedPropertyMapKey(
    const std::string& propertyName,
    const std::string& propertyValueStringified);
  uint32_t GenerateFormId();
  // The server's own forms whose saved ChangeForm could not be read at load,
  // by form id, with the profile id the record carries (-1 for none). They
  // are left on disk as they are and their ids are never generated again
  // (Thornswood #1269).
  const std::map<uint32_t, int32_t>& GetUnreadableChangeForms() const;
  // The same, for one profile: the form ids of its characters that were kept
  // aside, in id order. The gamemode reads it when it makes that profile a
  // new character, to tell the person the old one was kept.
  std::vector<uint32_t> GetUnreadableChangeFormsOfProfile(
    int32_t profileId) const;
  void SetRelootTime(const std::string& recordType,
                     std::chrono::system_clock::duration time);
  std::optional<std::chrono::system_clock::duration> GetRelootTime(
    const std::string& recordType) const;

  // Utility function to check if the provided baseId has the certain keyword
  bool HasKeyword(uint32_t baseId, const char* keyword);

  // Only for tests
  auto& GetGrids() { return grids; }

  // The clock every timer of this world runs on, reloot timers included
  // (Viet::Timer::SetClock). The system clock unless a test sets one it moves
  // itself; an empty clock puts the system clock back (Thornswood #2000).
  void SetTimerClock(Viet::Timer::Clock clock);

  // THORNSWOOD PATCH (Thornswood #3498). Now on the timers' clock: the
  // system clock, or the one SetTimerClock gave.
  std::chrono::system_clock::time_point GetTimerNow() const;

  void SetNpcSettings(
    std::unordered_map<std::string, NpcSettingsEntry>&& settings);
  void SetForbiddenRelootTypes(const std::set<std::string>& types);
  void SetForbiddenBaseContainerTypes(const std::set<std::string>& types);
  // True when a reference whose base is this record type starts with none
  // of the record's own contents (forbiddenBaseContainer).
  [[nodiscard]] bool IsBaseContainerForbidden(
    const std::string& type) const noexcept;
  void SetEnableConsoleCommandsForAllSetting(bool enable);

public:
  // The loaded plugins in load order, full and light, each with the slot the
  // game gives it. Converts ids and descriptors (FormDesc).
  espm::LoadOrder espmFiles;
  std::unordered_map<int32_t, std::set<uint32_t>> actorIdByProfileId;
  std::unordered_map<std::string, std::set<uint32_t>>
    actorIdByPrivateIndexedProperty;
  std::shared_ptr<spdlog::logger> logger;
  std::vector<std::shared_ptr<PartOneListener>> listeners;
  std::unordered_map<uint32_t, uint32_t> hosters;
  std::unordered_map<uint32_t, std::map<uint32_t, float>>
    activationChildsByActivationParent;

  // THORNSWOOD. The last number given by MpActor::NumberTeleportForOwnClient.
  uint32_t lastTeleportSeq = 0;

  bool isPapyrusHotReloadEnabled = false;

  bool npcEnabled = false;
  std::unordered_map<std::string, NpcSettingsEntry> npcSettings;
  NpcSettingsEntry defaultSetting;
  bool enableConsoleCommandsForAll = false;

  // THORNSWOOD. The three gates below decide which of the world's NPCs the
  // server is willing to take ownership of, and all three used to be settled
  // in C++ with no way to reach them. That meant a rebuild to answer a
  // question, which is the wrong price for a question you have to ask several
  // times before you get the answer right. They are read out of
  // server-settings.json now: see ScampServer.cpp.
  //
  // npcAllowEssential   essential, protected and unique actors. Off by
  //                     default, because these are the quest critical ones and
  //                     the server respawns them at their editor location with
  //                     a fresh inventory rather than letting them bleed out
  //                     the way the game does.
  // npcAllowCrimeFaction  members of any crime faction, which is every guard
  //                     and most townsfolk. Off by default: guards want a
  //                     crime system to react to and the server has none.
  bool npcAllowEssential = false;
  bool npcAllowCrimeFaction = false;

  // THORNSWOOD. Equipment validation, see ActionListener::OnUpdateEquipment.
  // Both default to upstream behaviour; a modded load order will want them
  // off, because both reject on grounds mod content trips by design.
  bool equipmentSlotCheckEnabled = true;
  bool equipmentSpellCheckEnabled = true;

  // THORNSWOOD. The third one, and the one that actually fires here. Upstream
  // refuses the WHOLE equipment update when any single worn item is one the
  // server has no record of, so one unknown item takes everything else off
  // with it. Measured on the live server on 20 September: 24 refusals over two
  // days, every one of them the same item, 0x13790 IronWarAxe, on every
  // character within seconds of spawning. Skyrim Unbound is in the load order
  // and hands out starting gear inside the client's own game, which the server
  // never learns about, so the very first equipment update a new character
  // sends is refused and every one after it is too.
  //
  // With this off, an item the server does not know about is dropped from the
  // update and the rest of it is accepted, which is the difference between
  // wearing everything but the axe and wearing nothing at all.
  bool equipmentInventoryCheckEnabled = true;
  // THORNSWOOD #2262. Ask the gamemode about each item an equipment update
  // puts on (onEquipItemAttempt). Off by default.
  bool equipItemAttemptEnabled = false;

  // THORNSWOOD (Thornswood #8348). MpActor::DropItem's limit, for this
  // world: drops stop after kMaxDrops drops (each takes a form id) until the
  // server restarts.
  static constexpr int kMaxDrops = 1'000'000;
  int numDrops = 0;

  // Races the server refuses to take over. The playable ten are deliberately
  // NOT in this default any more. They were, and since every human, elf, orc,
  // khajiit and argonian in the game is one of them, that single line was the
  // whole reason a world with npcEnabled turned on still had nobody in it.
  // The only upstream test for this feature is a cow, which is the tell.
  std::vector<uint32_t> bannedEspmCharacterRaceIds = {
    0x000e7713, 0x00012e82, 0x001052a3, 0x00088884, 0x0008883a, 0x00088846,
    0x00108272, 0x000a82b9, 0x0008883c, 0x00088794, 0x00088845, 0x0008883d,
    0x00088844, 0x00088840, 0x000a82ba,

    /* Mannequin */
    0x0010760a
  };

  // What game scripts added to leveled lists and form lists (AddForm),
  // drawn from with the records' own entries (Thornswood #10115).
  ScriptAddedForms scriptAddedForms;

  ConditionsEvaluatorSettings conditionsEvaluatorSettings;
  ConditionFunctionMap conditionFunctionMap;

  // THORNSWOOD (the Server Mechanics package's admin panels). Runtime
  // values the gamemode sets from its saved settings: a spell's base damage
  // by spell id, a weapon's or an arrow's base damage by form id, and the
  // recipe editor's recipes by COBJ id. The plugins are never changed; each
  // replaces the record's own number where the damage formula and the craft
  // read it (TES5DamageFormula, CraftService), and is set whole each time.
  std::unordered_map<uint32_t, float> spellDamageOverrides;
  EquipmentBaseOverrides equipmentBaseOverrides;
  RuntimeCrafting runtimeCrafting;

  // THORNSWOOD (Thornswood #8986). How long each attack runs and when its
  // blows land, by behaviour project and event; the gamemode sets it whole
  // from the content build's table (ScampServer setAttackTimings). A server
  // NPC swings only an attack it has (ActionListener::ServerNpcAttack).
  AttackTimings attackTimings;

  // Staff-level percentages multiply the existing damage formula exactly
  // once. Native difficulty, resistances, equipment, tiers and perks remain.
  struct CombatRuleOverrides
  {
    float playerToPlayer = 100.f;
    float playerToNpc = 100.f;
    float npcToPlayer = 100.f;
    float sneakAttack = 100.f;
  };
  const CombatRuleOverrides& GetCombatRuleOverrides() const;
  void SetCombatRuleOverrides(const CombatRuleOverrides& values);
  float CombatDirectionMultiplier(const MpActor& aggressor, const MpActor& target) const;
  // Absolute base values for the Player NPC only. A missing field uses
  // the race record; zero is a valid regeneration rate. Race 0 denotes
  // the realm-wide defaults, with race-specific values taking precedence.
  // Carry weight and speed are applied by the owner to its native AVs;
  // their defaults are the game settings, rather than RACE DATA pools.
  using PlayerBaseFields = std::map<espm::ActorValue, float>;
  using PlayerBaseOverrides = std::map<uint32_t, PlayerBaseFields>;
  const PlayerBaseOverrides& GetPlayerBaseOverrides() const;
  PlayerBaseFields PlayerBaseFieldsFor(uint32_t raceId) const;
  bool IsPlayableRace(uint32_t raceId);
  void ReplacePlayerBaseOverrides(PlayerBaseOverrides values);

  // THORNSWOOD (the package's persistence fences). A fence asks for a save
  // of 1 to 64 references now and says when the save batch that carries all
  // of them has been acknowledged by storage. Begin throws when the storage
  // cannot say a save is durable; Poll is false while waiting, true once
  // every reference's save is acknowledged, and throws once the fence is
  // invalidated (the world cleared, or one of its ids reused). Cancel only
  // stops tracking.
  bool SupportsPersistenceFences() const;
  uint32_t BeginPersistenceFence(const std::vector<uint32_t>& formIds);
  bool PollPersistenceFence(uint32_t ticket) const;
  void CancelPersistenceFence(uint32_t ticket);
  std::vector<GameModeEvent*> currentGameModeEventsStack;

private:

  void RememberInventoryReceipt(MpObjectReference& ref);
  void ForgetInventoryReceipt(MpObjectReference& ref);
  void KeepUnreadableChangeForm(uint32_t formId, int32_t profileId);
  // Drops GetAllForms' answer for the plugin that owns formId, so the next
  // call lists that plugin again. Every change to the forms GetAllForms reads
  // (forms, the deferred ChangeForms, the attach failures) calls it
  // (Thornswood #8316).
  void ForgetAllFormsOf(uint32_t formId);
  // Who wants a reference made. Stream: its cell streams in around a person.
  // ById: something asked for this one by its id (LookupFormById). ByScript:
  // a script named it (LookupFormForScript). A reference placed initially
  // disabled is made, disabled, when it is asked for, when it has a saved
  // change form or when its enable parent shows it; one of a base type the
  // server leaves out of a cell, only for a script or a saved change form
  // (Thornswood #8917).
  enum class FormAsk
  {
    Stream,
    ById,
    ByScript
  };
  const std::shared_ptr<MpForm>& LookupOrLoadForm(
    uint32_t formId, std::stringstream* optionalOutTrace, FormAsk ask);
  struct EnableState
  {
    // Off as the plugins place it, and off now.
    bool placed = false;
    bool now = false;
    // What its enable parent says of it. Nothing when it has none, or one
    // that was never switched and lets it show: then its own record or save
    // says it.
    std::optional<bool> byParent;
  };
  EnableState ReadEnableState(uint32_t formId) const;
  std::vector<EnableParents::ParentOf> ReadEnableParents(
    uint32_t formId) const;
  void NoteEnableParent(uint32_t childId, bool serverMakes,
                        uint32_t cellOrWorld);
  void SwitchEnableChildren(uint32_t parentId, bool parentDisabled);
  std::vector<MpActor*> GetPeopleIn(uint32_t cellOrWorld) const;
  void TellSwitchedEnableParent(MpActor& person, uint32_t parentId);
  bool AttachEspmRecord(const espm::CombineBrowser& br,
                        const espm::RecordHeader* record,
                        const espm::IdMapping& mapping,
                        std::stringstream* optionalOutTrace = nullptr,
                        FormAsk ask = FormAsk::Stream);

  bool LoadForm(uint32_t formId, std::stringstream* optionalOutTrace = nullptr,
                FormAsk ask = FormAsk::Stream);
  void TickSaveStorage(const std::chrono::system_clock::time_point& now);
  void TickSaveStorageImpl(const std::chrono::system_clock::time_point& now);
  void CheckSaveCompletionProgress() const;
  void TickTimers(const std::chrono::system_clock::time_point& now);
  [[nodiscard]] bool NpcSourceFilesOverriden() const noexcept;
  [[nodiscard]] bool IsNpcAllowed(uint32_t refrId) const noexcept;
  // Place in espmFiles of the plugin that owns formId, or nothing when no
  // loaded plugin does.
  [[nodiscard]] std::optional<size_t> GetFileIdx(
    uint32_t formId) const noexcept;
  [[nodiscard]] bool IsRelootForbidden(std::string type) const noexcept;

private:
  struct GridInfo
  {
    std::shared_ptr<GridImpl<MpObjectReference*>> grid =
      std::make_shared<GridImpl<MpObjectReference*>>();
    std::map<int16_t, std::map<int16_t, bool>> loadedChunks;
  };

  CombatRuleOverrides combatRuleOverrides;
  PlayerBaseOverrides playerBaseOverrides;
  std::unordered_map<uint32_t, std::shared_ptr<MpForm>> forms;
  std::unordered_map<std::string, size_t> loadOrderMap;
  std::unordered_map<uint32_t, GridInfo> grids;
  std::unique_ptr<MakeID> formIdxManager;
  std::vector<MpObjectReference*> refrByIdxUnreliable;
  espm::Loader* espm = nullptr;
  FormCallbacksFactory formCallbacksFactory;
  std::unique_ptr<espm::CompressedFieldsCache> espmCache;

  struct Impl;
  std::shared_ptr<Impl> pImpl;
  Viet::Timer timerEffects, timerRegular;
  std::chrono::steady_clock::time_point worldStartTime;
};
