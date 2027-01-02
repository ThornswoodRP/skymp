#include "WorldState.h"
#include "EvaluateTemplate.h"
#include "FormCallbacks.h"
#include "LeveledListUtils.h"
#include "LocationalDataUtils.h"
#include "MpActor.h"
#include "MerchantTransferController.h"
#include "MpChangeForms.h"
#include "MpObjectReference.h"
#include "PendingSaveBatch.h"
#include "GlobalVariables.h"
#include "MagicEffectScripts.h"
#include "Quests.h"
#include "libespm/ACHR.h"
#include "libespm/Convert.h"
#include "libespm/ARMO.h"
#include "libespm/FACT.h"
#include "libespm/GMST.h"
#include "libespm/GroupUtils.h"
#include "libespm/RACE.h"
#include "libespm/RELA.h"
#include "libespm/RecordFlags.h"
#include "libespm/ScriptData.h"
#include "SpSnippet.h"
#include "SpellcastingRobes.h"
#include "WorldGround.h"
#include "WorldWater.h"
#include "papyrus-vm/CIString.h"
#include "papyrus-vm/Reader.h"
#include "papyrus-vm/Utils.h"
#include "script_classes/PapyrusClassesFactory.h"
#include "script_compatibility_policies/PapyrusCompatibilityPolicyFactory.h"
#include "script_storages/IScriptStorage.h"
#include <ScopedTask.h>
#include <Timer.h>
#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <antigo/Context.h>
#include <deque>
#include <exception>
#include <fmt/format.h>
#include <fmt/ranges.h>
#include <iterator>
#include <optional>
#include <save_storages/ISaveStorage.h>
#include <thread>
#include <unordered_map>
#include <unordered_set>

namespace {

using SaveOrigin = std::weak_ptr<MpForm>;
using PendingSave = PendingSaveDetail::Entry<MpChangeForm, SaveOrigin>;
using PendingChanges = std::map<FormDesc, PendingSave>;
using SaveBatch = PendingSaveDetail::Batch<MpChangeForm, FormDesc, SaveOrigin>;

class SavingSuspension
{
public:
  SavingSuspension(bool& flag, bool suspend) : flag(flag), previous(flag)
  { flag = flag || suspend; }
  ~SavingSuspension() { flag = previous; }
  SavingSuspension(const SavingSuspension&) = delete;
  SavingSuspension& operator=(const SavingSuspension&) = delete;
private:
  bool& flag;
  const bool previous;
};

void QueueChangeForm(PendingChanges& pending, MpChangeForm&& snapshot,
                     SaveOrigin origin)
{
  auto found = pending.find(snapshot.formDesc);
  if (found == pending.end()) {
    const auto identity = snapshot.formDesc;
    pending.emplace(identity, PendingSave{std::move(snapshot), std::move(origin)});
    return;
  }
  auto& queued = found->second.snapshot;
  // Prepare optional maps before replacing the accepted snapshot on MSVC.
  static_assert(std::is_nothrow_move_assignable_v<std::remove_reference_t<decltype(*snapshot.setNodeTextureSet)>>);
  static_assert(std::is_nothrow_move_assignable_v<std::remove_reference_t<decltype(*snapshot.setNodeScale)>>);
  const bool hadTextures = queued.setNodeTextureSet.has_value();
  const bool hadScales = queued.setNodeScale.has_value();
  try {
    if (snapshot.setNodeTextureSet && !hadTextures) queued.setNodeTextureSet.emplace();
    if (snapshot.setNodeScale && !hadScales) queued.setNodeScale.emplace();
  } catch (...) {
    if (!hadTextures) queued.setNodeTextureSet.reset();
    if (!hadScales) queued.setNodeScale.reset();
    throw;
  }
  queued = std::move(snapshot);
  found->second.origin = std::move(origin);
}

struct RelootTimeForTypesEntry
{
  std::string recordType;
  std::chrono::system_clock::duration time;

  Viet::Timer timer;
};
}

struct WorldState::Impl
{
  WorldGround ground;
  WorldWater water;
  std::optional<std::vector<uint32_t>> spellcastingRobes;
  // Thornswood #10547: sorted. The second is by character.
  std::vector<uint32_t> memberRobes;
  std::unordered_map<uint32_t, std::vector<uint32_t>> ownRobes;
  // Thornswood #9063: the float game settings by lowercase editor id.
  std::optional<std::unordered_map<std::string, float>> floatGameSettings;
  // THORNSWOOD (Thornswood #8190): ranks by the two base ids, the lower first.
  std::optional<std::map<std::pair<uint32_t, uint32_t>, int32_t>>
    relationships;
  // THORNSWOOD (Thornswood #9077). Primitive::PersonTriggerLayers of the
  // attached plugins, read once.
  std::optional<std::set<uint32_t>> personTriggerLayers;
  // THORNSWOOD (Thornswood #8917).
  EnableParents enableParents;
  // The parents whose children are being switched right now: records that
  // name each other as parents would otherwise switch each other for ever.
  std::set<uint32_t> switchingEnableParents;
  // The references LoadForm is making right now. Making one can hold its
  // enable parent, whose switch reaches back to this one.
  std::set<uint32_t> loadingForms;
  // THORNSWOOD (Thornswood #9953). See DetachWhenNobodyNear.
  std::vector<uint32_t> nobodyNear;
  const std::thread::id ownerThread = std::this_thread::get_id();
  enum class CompletionPhase { Active, Completing, Completed, Failed };
  CompletionPhase completionPhase = CompletionPhase::Active;
  std::optional<std::chrono::steady_clock::time_point> completionDeadline;
  std::shared_ptr<MerchantTransferController> merchantTransfers;
  using ReceiptKey = std::pair<FormDesc, int32_t>;
  struct SavedReceipt
  {
    std::string dump;
    std::weak_ptr<MpForm> form;
  };
  std::map<ReceiptKey, SavedReceipt> savedInventoryReceipts;
  PendingChanges pendingChanges;
  std::vector<SaveOrigin> initializingForms;
  // Failed submissions retain exact snapshots independently of actor indices
  // and live state, until a correlated acknowledgement completes.
  SaveBatch retryBatch;
  struct SaveAttempt
  {
    enum class Phase { Submitting, Waiting, Retired };
    SaveBatch backup;
    Phase phase = Phase::Submitting;
    std::optional<std::exception_ptr> stagedOutcome;
    bool outcomeSeen = false;
    bool duplicateOutcome = false;
    // THORNSWOOD (persistence fences): which submission this is, so a fence
    // names the batch that carries its references without keeping a pointer
    // an allocation could reuse.
    uint64_t sequence = 0;
    // THORNSWOOD (Thornswood #10764): when it went to the storage.
    std::chrono::steady_clock::time_point submittedAt;
  };
  std::shared_ptr<SaveAttempt> activeSave;
  uint64_t nextSaveSequence = 0;
  // THORNSWOOD (Thornswood #10764). The batches written while the server
  // stops, each timed from its submission to its outcome, for the line
  // CompleteSavesForShutdown says.
  struct
  {
    size_t batches = 0, rows = 0, slowestRows = 0;
    double slowestMs = 0;
  } stopWrites;
  void CountStopWrite(const SaveAttempt& attempt) noexcept
  {
    const double ms = std::chrono::duration<double, std::milli>(
      std::chrono::steady_clock::now() - attempt.submittedAt).count();
    ++stopWrites.batches;
    stopWrites.rows += attempt.backup.rows.size();
    if (ms > stopWrites.slowestMs) {
      stopWrites.slowestMs = ms;
      stopWrites.slowestRows = attempt.backup.rows.size();
    }
  }

  // THORNSWOOD (the Server Mechanics package's persistence fences). Each
  // target is a reference whose save the fence waits for: submittedIn is the
  // sequence of the batch that carries a snapshot taken after the fence
  // began (0 while none does), acknowledged once that batch's outcome came
  // back without an error.
  struct FenceTarget
  {
    uint32_t formId = 0;
    FormDesc formDesc;
    uint64_t submittedIn = 0;
    bool acknowledged = false;
  };
  struct PersistenceFence
  {
    std::vector<FenceTarget> targets;
    bool invalidated = false;
  };
  std::map<uint32_t, PersistenceFence> persistenceFences;
  uint32_t nextFenceTicket = 0;

  void MarkFencesSubmitted(const SaveAttempt& attempt)
  {
    for (auto& [ticket, fence] : persistenceFences) {
      for (auto& target : fence.targets) {
        if (!target.acknowledged && target.submittedIn == 0 &&
            attempt.backup.origins.count(target.formDesc)) {
          target.submittedIn = attempt.sequence;
        }
      }
    }
  }
  void SettleFences(uint64_t sequence, bool saved)
  {
    for (auto& [ticket, fence] : persistenceFences) {
      for (auto& target : fence.targets) {
        if (target.submittedIn != sequence || target.acknowledged) continue;
        // A failed batch goes back to the retry batch whole; its targets
        // wait for the batch that carries it next.
        if (saved) target.acknowledged = true;
        else target.submittedIn = 0;
      }
    }
  }
  void InvalidateFencesOf(uint32_t formId)
  {
    for (auto& [ticket, fence] : persistenceFences) {
      for (const auto& target : fence.targets) {
        if (target.formId == formId && !target.acknowledged) {
          fence.invalidated = true;
        }
      }
    }
  }

  std::shared_ptr<
    Viet::ISaveStorage<MpChangeForm, FormDesc, std::vector<FormDesc>>>
    saveStorage;
  std::shared_ptr<IScriptStorage> scriptStorage;
  bool saveStorageBusy = false;
  bool saveStoragePumping = false;
  std::atomic<bool> saveStorageFailed = false;
  std::shared_ptr<VirtualMachine> vm;
  uint32_t nextId = 0xff000000;
  // The server's own forms (ff...) whose saved ChangeForm LoadChangeForm could
  // not read, by form id, with the profile the record belongs to. They are
  // not loaded, and GenerateFormId never hands out one of their ids, so the
  // record on disk is kept as it is instead of being overwritten by the next
  // new character (Thornswood #1269).
  std::map<uint32_t, int32_t> unreadableChangeForms;
  std::shared_ptr<IPapyrusCompatibilityPolicy> policy;
  std::unique_ptr<Quests> quests;
  std::unordered_map<uint32_t, uint32_t> itemHolders; // Thornswood #8404
  std::unique_ptr<MagicEffectScripts> magicEffectScripts;
  std::unique_ptr<GlobalVariables> globalVariables;
  std::unordered_map<uint32_t, MpChangeForm> changeFormsForDeferredLoad;
  bool chunkLoadingInProgress = false;
  bool formLoadingInProgress = false;
  std::vector<RelootTimeForTypesEntry> relootTimeForTypes;
  // The clock SetTimerClock gave, for reloot timers made after it.
  Viet::Timer::Clock timerClock;
  std::set<std::string> forbiddenRelootTypes;
  std::set<std::string> forbiddenBaseContainerTypes;
  std::vector<std::unique_ptr<IPapyrusClassBase>> classes;
  // By GetAllForms' modIndex
  std::unordered_map<uint32_t, std::shared_ptr<std::vector<uint32_t>>>
    allFormsByModIndexCache;
  std::vector<uint32_t> attachEspmRecordFailures;
  std::optional<std::vector<uint32_t>> placedActorIds;
  // THORNSWOOD (Thornswood #8376). Placed actors by base, for
  // CountDeadActorsOfBase.
  std::optional<std::unordered_map<uint32_t, std::vector<uint32_t>>>
    placedActorsByBase;
  std::unordered_set<uint32_t> npcPlacementExclusions;
  // Thornswood #8886. See SetServerMadeNpcPlacements.
  std::unordered_set<uint32_t> serverMadeNpcPlacements;
  // Thornswood #9060. See FirstAskForMissingScript.
  std::unordered_set<CIString, CIHash, CIEqual> missingScriptsSaid;

  void FailSave(const std::shared_ptr<SaveAttempt>& attempt) noexcept
  {
    if (activeSave != attempt || attempt->phase == SaveAttempt::Phase::Retired) return;
    saveStorageFailed = true;
    attempt->phase = SaveAttempt::Phase::Retired;
    SettleFences(attempt->sequence, false);
    saveStorageBusy = false;
    // Only this current attempt can populate retry while it is in flight.
    retryBatch.Swap(attempt->backup);
    activeSave.reset();
  }
};

WorldState::~WorldState()
{
  pImpl->merchantTransfers.reset();
  pImpl->savedInventoryReceipts.clear();
}

WorldState::WorldState()
  : worldStartTime(std::chrono::steady_clock::now())
{
  logger.reset(new spdlog::logger("empty logger"));

  pImpl.reset(new Impl);
  pImpl->policy = PapyrusCompatibilityPolicyFactory::Create(this);
  pImpl->merchantTransfers = std::make_shared<MerchantTransferController>(*this);
}

void WorldState::Clear()
{
  // Ids can be handed out again after this: no fence may be answered by a
  // save of whatever takes one of its ids next.
  for (auto& item : pImpl->persistenceFences) item.second.invalidated = true;
  pImpl->savedInventoryReceipts.clear();
  if (pImpl->merchantTransfers) {
    pImpl->merchantTransfers = std::make_shared<MerchantTransferController>(*this);
  }
  forms.clear();
  pImpl->allFormsByModIndexCache.clear();
  grids.clear();
  pImpl->nobodyNear.clear();
  formIdxManager.reset();
  scriptAddedForms.Clear();
}

const std::chrono::steady_clock::time_point& WorldState::GetStartPoint() const
{
  return worldStartTime;
}

bool WorldState::HasSaveStorageFailure() const noexcept
{
  return pImpl->saveStorageFailed.load();
}

const WorldState::PlayerBaseOverrides& WorldState::GetPlayerBaseOverrides() const
{
  return playerBaseOverrides;
}

WorldState::PlayerBaseFields WorldState::PlayerBaseFieldsFor(uint32_t raceId) const
{
  PlayerBaseFields fields;
  if (const auto global = playerBaseOverrides.find(0); global != playerBaseOverrides.end()) {
    fields = global->second;
  }
  if (const auto race = playerBaseOverrides.find(raceId); race != playerBaseOverrides.end()) {
    for (const auto& [av, value] : race->second) fields[av] = value;
  }
  return fields;
}

bool WorldState::IsPlayableRace(uint32_t raceId)
{
  if (!HasEspm()) return false;
  const auto* rec = espm::Convert<espm::RACE>(GetEspm().GetBrowser().LookupById(raceId).rec);
  return rec && !(rec->GetFlags() & 0x20) &&
    (rec->GetData(GetEspmCache()).flags & espm::RACE::kPlayable);
}

void WorldState::ReplacePlayerBaseOverrides(PlayerBaseOverrides values)
{
  for (const auto& [race, fields] : values) {
    if (race && !IsPlayableRace(race)) throw std::runtime_error("Invalid player base race");
    for (const auto& [av, value] : fields) {
      const bool vital = av == espm::ActorValue::Health || av == espm::ActorValue::Stamina ||
        av == espm::ActorValue::Magicka;
      const bool rate = av == espm::ActorValue::HealRate || av == espm::ActorValue::StaminaRate ||
        av == espm::ActorValue::MagickaRate;
      const bool carry = av == espm::ActorValue::CarryWeight;
      const bool speed = av == espm::ActorValue::SpeedMult;
      if (!std::isfinite(value) || (!vital && !rate && !carry && !speed) ||
          (vital && (value < 1.f || value > 10000.f)) ||
          (rate && (value < 0.f || value > 100.f)) ||
          (carry && (value < 0.f || value > 10000.f)) ||
          (speed && (value < 1.f || value > 1000.f))) {
        throw std::runtime_error("Invalid player base value");
      }
    }
  }
  std::erase_if(values, [](const auto& entry) { return entry.second.empty(); });
  if (values == playerBaseOverrides) return;
  std::vector<std::pair<MpActor*, BaseActorValues>> refresh;
  playerBaseOverrides.swap(values);
  try {
    for (const auto& [id, form] : forms) {
      if (auto* actor = form->AsActor(); actor && actor->GetBaseId() == 0x7) {
        refresh.emplace_back(actor, actor->GetBaseValues());
      }
    }
  } catch (...) {
    playerBaseOverrides.swap(values);
    throw;
  }
  for (const auto& [actor, base] : refresh) actor->RefreshPlayerBase(base);
}

const WorldState::CombatRuleOverrides& WorldState::GetCombatRuleOverrides() const
{
  return combatRuleOverrides;
}

void WorldState::SetCombatRuleOverrides(const CombatRuleOverrides& values)
{
  for (const float value : {values.playerToPlayer, values.playerToNpc,
                            values.npcToPlayer, values.sneakAttack}) {
    if (!std::isfinite(value) || value < 0.f || value > 1000.f) {
      throw std::runtime_error("Invalid combat rule percentage");
    }
  }
  combatRuleOverrides = values;
}

float WorldState::CombatDirectionMultiplier(const MpActor& aggressor,
                                           const MpActor& target) const
{
  const auto& rules = combatRuleOverrides;
  if (aggressor.IsCreatedAsPlayer()) {
    return (target.IsCreatedAsPlayer() ? rules.playerToPlayer : rules.playerToNpc) / 100.f;
  }
  return target.IsCreatedAsPlayer() ? rules.npcToPlayer / 100.f : 1.f;
}

void WorldState::AttachEspm(espm::Loader* espm_,
                            const FormCallbacksFactory& formCallbacksFactory_)
{
  playerBaseOverrides.clear();
  espm = espm_;
  formCallbacksFactory = formCallbacksFactory_;
  espmCache.reset(new espm::CompressedFieldsCache);
  espmFiles = espm->GetLoadOrder();
  pImpl->water = WorldWater();
  pImpl->placedActorIds.reset();
  pImpl->placedActorsByBase.reset();
  pImpl->spellcastingRobes.reset();
  pImpl->floatGameSettings.reset();
  pImpl->relationships.reset();
  pImpl->personTriggerLayers.reset();
}

float WorldState::GetGameSetting(std::string_view editorId,
                                 float gameDefault) const
{
  auto lower = [](std::string_view text) {
    std::string result(text);
    std::transform(result.begin(), result.end(), result.begin(),
                   [](unsigned char c) { return std::tolower(c); });
    return result;
  };
  if (!HasEspm()) {
    return gameDefault;
  }
  if (!pImpl->floatGameSettings) {
    auto& browser = GetEspm().GetBrowser();
    auto& cache = browser.GetCache();
    std::unordered_map<std::string, float> settings;
    // Latest plugin first (GetDistinctRecordsByType), so the first of an
    // editor id is the one the load order ends with.
    for (const auto& lookup : browser.GetDistinctRecordsByType("GMST")) {
      const auto* setting = espm::Convert<espm::GMST>(lookup.rec);
      if (!setting) {
        continue;
      }
      const char* name = setting->GetEditorId(cache);
      if (!name) {
        continue;
      }
      const float value = setting->GetData(cache).value;
      if (name[0] == 'f' || name[0] == 'F') {
        settings.emplace(lower(name), value);
      } else if (name[0] == 'i' || name[0] == 'I') {
        // THORNSWOOD (Thornswood #9919). A whole number (the levels a soul's
        // size starts at) is written as one.
        int32_t whole = 0;
        std::memcpy(&whole, &value, sizeof(whole));
        settings.emplace(lower(name), static_cast<float>(whole));
      }
    }
    pImpl->floatGameSettings = std::move(settings);
  }
  const auto it = pImpl->floatGameSettings->find(lower(editorId));
  return it == pImpl->floatGameSettings->end() ? gameDefault : it->second;
}

std::vector<std::pair<uint32_t, int32_t>> WorldState::GetFactionReactions(
  uint32_t factionId)
{
  std::vector<std::pair<uint32_t, int32_t>> result;
  if (!HasEspm()) {
    return result;
  }
  const auto lookup = GetEspm().GetBrowser().LookupById(factionId);
  const auto faction = espm::Convert<espm::FACT>(lookup.rec);
  if (!faction) {
    return result;
  }
  for (const auto& relation :
       faction->GetData(GetEspmCache()).interfactionRelations) {
    result.emplace_back(lookup.ToGlobalId(relation.factionFormId),
                        static_cast<int32_t>(relation.combat));
  }
  return result;
}

int32_t WorldState::GetRelationshipRank(uint32_t baseId,
                                        uint32_t otherBaseId) const
{
  if (!HasEspm()) {
    return 0;
  }
  if (!pImpl->relationships) {
    auto& browser = GetEspm().GetBrowser();
    std::map<std::pair<uint32_t, uint32_t>, int32_t> ranks;
    // Latest plugin first (GetDistinctRecordsByType), so the first record of
    // two NPCs is the one the load order ends with.
    for (const auto& lookup :
         browser.GetDistinctRecordsByType(espm::RELA::kType)) {
      if (lookup.rec->GetFlags() & espm::RecordFlags::Deleted) {
        continue;
      }
      const auto data =
        espm::Convert<espm::RELA>(lookup.rec)->GetData(browser.GetCache());
      if (data.parentId && data.childId) {
        ranks.emplace(std::minmax({ lookup.ToGlobalId(data.parentId),
                                    lookup.ToGlobalId(data.childId) }),
                      data.rank);
      }
    }
    pImpl->relationships = std::move(ranks);
  }
  const auto it =
    pImpl->relationships->find(std::minmax({ baseId, otherBaseId }));
  return it == pImpl->relationships->end() ? 0 : it->second;
}

const std::vector<uint32_t>* WorldState::GetSpellcastingRobes() const
{
  // This is a Thornswood gameplay rule. Other SkyMP worlds keep their rules.
  if (!HasEspmFile("Thornswood-Content.esp")) {
    return nullptr;
  }
  if (pImpl->spellcastingRobes) {
    return &*pImpl->spellcastingRobes;
  }
  auto& browser = GetEspm().GetBrowser();
  auto& cache = browser.GetCache();
  std::vector<uint32_t> robes;
  for (const auto& lookup : browser.GetDistinctRecordsByType("ARMO")) {
    if (!lookup.rec || lookup.rec->GetType() != espm::ARMO::kType) {
      continue;
    }
    const auto* armor = static_cast<const espm::ARMO*>(lookup.rec);
    const auto id = lookup.ToGlobalId(armor->GetId());
    const auto* editorId = armor->GetEditorId(cache);
    if (id == 0 || !editorId || !*editorId) {
      continue;
    }
    try {
      const auto data = armor->GetData(cache);
      const auto slots = data.bod2.present ? data.bod2.bodyPartFlags
                                           : data.bodt.bodyPartFlags;
      const bool clothing = data.bod2.present
        ? data.bod2.skill == 2
        : data.bodt.present && data.bodt.skill == 2;
      if (SpellcastingRobes::IsRobe(editorId, slots, clothing) &&
          !std::binary_search(pImpl->memberRobes.begin(),
                              pImpl->memberRobes.end(), id)) {
        robes.push_back(id);
      }
    } catch (const std::runtime_error&) {
      // A record without usable armor data cannot be a wearable robe.
    }
  }
  std::sort(robes.begin(), robes.end());
  pImpl->spellcastingRobes = std::move(robes);
  return &*pImpl->spellcastingRobes;
}

namespace {
std::vector<uint32_t> SortedOnce(std::vector<uint32_t> formIds)
{
  std::sort(formIds.begin(), formIds.end());
  formIds.erase(std::unique(formIds.begin(), formIds.end()), formIds.end());
  return formIds;
}
}

bool WorldState::SetMemberRobes(std::vector<uint32_t> formIds)
{
  auto next = SortedOnce(std::move(formIds));
  if (next == pImpl->memberRobes) {
    return false;
  }
  pImpl->memberRobes = std::move(next);
  pImpl->spellcastingRobes.reset();
  return true;
}

bool WorldState::SetOwnRobes(uint32_t actorFormId,
                             std::vector<uint32_t> formIds)
{
  auto next = SortedOnce(std::move(formIds));
  const auto it = pImpl->ownRobes.find(actorFormId);
  if (it == pImpl->ownRobes.end() ? next.empty() : it->second == next) {
    return false;
  }
  if (next.empty()) {
    pImpl->ownRobes.erase(it);
  } else {
    pImpl->ownRobes[actorFormId] = std::move(next);
  }
  return true;
}

SpellcastingRobes::RobesFor WorldState::GetSpellcastingRobesFor(
  uint32_t actorFormId) const
{
  const auto it = pImpl->ownRobes.find(actorFormId);
  return { GetSpellcastingRobes(),
           it == pImpl->ownRobes.end() ? nullptr : &it->second };
}

std::optional<std::string> WorldState::GetSpellcastingRobesDump(
  uint32_t actorFormId) const
{
  const auto robes = GetSpellcastingRobesFor(actorFormId);
  if (!robes) {
    return std::nullopt;
  }
  auto forms = nlohmann::json::array();
  for (const auto* list : { robes.everybody, robes.own }) {
    if (!list) {
      continue;
    }
    for (const auto id : *list) {
      const auto desc = FormDesc::FromFormId(id, espmFiles);
      forms.push_back({ desc.shortFormId, desc.file });
    }
  }
  return forms.dump();
}

void WorldState::AttachSaveStorage(
  std::shared_ptr<
    Viet::ISaveStorage<MpChangeForm, FormDesc, std::vector<FormDesc>>>
    saveStorage)
{
  if (pImpl->completionPhase != Impl::CompletionPhase::Active) {
    pImpl->saveStorageFailed = true;
    throw std::runtime_error("Cannot attach save storage after terminal completion begins");
  }
  if (pImpl->saveStoragePumping) {
    throw std::runtime_error("Cannot attach save storage during a save pump");
  }
  if (pImpl->saveStorage == saveStorage) {
    return;
  }
  if (saveStorage && !saveStorage->SupportsUpsertOutcomes()) {
    throw std::runtime_error("World saves require correlated storage outcomes");
  }
  if (pImpl->saveStorage &&
      (pImpl->saveStorageBusy || !pImpl->pendingChanges.empty() ||
       !pImpl->retryBatch.rows.empty())) {
    throw std::runtime_error("Cannot replace save storage with pending saves");
  }
  spdlog::info("AttachSaveStorage - db fixes installed");

  pImpl->saveStorage = saveStorage;
}

void WorldState::AttachScriptStorage(
  std::shared_ptr<IScriptStorage> scriptStorage)
{
  pImpl->scriptStorage = scriptStorage;
}

void WorldState::AddForm(std::unique_ptr<MpForm> form, uint32_t formId,
                         bool skipChecks,
                         const MpChangeForm* optionalChangeFormToApply)
{
  if (!skipChecks && forms.find(formId) != forms.end()) {
    throw std::runtime_error(
      fmt::format("Form with id {:x} already exists", formId));
  }
  // A reused id cannot confirm a save of the reference it used to name.
  if (!pImpl->persistenceFences.empty()) pImpl->InvalidateFencesOf(formId);

  // Bind Init saves without publishing a partially initialized form. Keep all
  // nested owners available when an inner Init requests a save of its parent.
  auto ownedForm = std::shared_ptr<MpForm>(std::move(form));
  auto& initializing = pImpl->initializingForms;
  initializing.push_back(ownedForm);
  Viet::ScopedTask<std::vector<SaveOrigin>> restoreInitializing(
    [](auto& owners) { owners.pop_back(); }, initializing);

  // Assign formIndex before Init
  if (auto refr = ownedForm->AsObjectReference()) {
    if (!formIdxManager) {
      formIdxManager.reset(new MakeID(FormIndex::g_invalidIdx - 1));
    }

    if (!formIdxManager->CreateID(refr->idx)) {
      throw std::runtime_error("CreateID failed");
    }

    if (refrByIdxUnreliable.size() <= refr->GetIdx()) {
      refrByIdxUnreliable.resize(refr->GetIdx() + 1, nullptr);
    }
    refrByIdxUnreliable[refr->GetIdx()] = refr;
  }

  // MpObjectReference::Init requests save for newly created forms. That's why
  // we want formIndex to be assigned before init.
  // THORNSWOOD PATCH (Thornswood #1277). A form whose Init throws is never
  // inserted and is freed on the way out, so its lookup entry and its index
  // are given back here rather than left pointing at it.
  try {
    ownedForm->Init(this, formId, optionalChangeFormToApply != nullptr);
  } catch (...) {
    if (auto refr = ownedForm->AsObjectReference()) {
      ForgetRefrByIdx(refr);
      if (formIdxManager) {
        formIdxManager->DestroyID(refr->idx);
      }
    }
    throw;
  }

  auto it = forms.insert({ formId, std::move(ownedForm) }).first;
  ForgetAllFormsOf(formId);

  if (optionalChangeFormToApply) {
    auto refr = it->second->AsObjectReference();
    if (!refr) {
      forms.erase(it); // Rollback changes due to exception
      ForgetAllFormsOf(formId);
      throw std::runtime_error(
        "Unable to apply ChangeForm, cast to ObjectReference failed");
    }
    refr->ApplyChangeForm(*optionalChangeFormToApply);
  }
}

uint32_t WorldState::FindFurniturePlacement(uint32_t baseId,
                                            const std::string& marker) const
{
  const auto dump = nlohmann::json(marker).dump();
  uint32_t found = 0;
  for (const auto& [id, form] : forms) {
    const auto* ref = form->AsObjectReference();
    if (id < 0xff000000 || !ref || ref->AsActor() || ref->IsDeleted() ||
        ref->GetDynamicFields().GetValueDump(
          MpObjectReference::kFurniturePlacementMarker) != dump) {
      continue;
    }
    if (found || ref->GetBaseId() != baseId) {
      throw std::runtime_error(
        "Furniture placement marker matches an unexpected reference");
    }
    found = id;
  }
  return found;
}

uint32_t WorldState::FindFerryDeck(uint32_t baseId,
                                   const std::string& marker) const
{
  const auto dump = nlohmann::json(marker).dump();
  uint32_t found = 0;
  for (const auto& [id, form] : forms) {
    const auto* ref = form->AsObjectReference();
    if (!ref || ref->GetDynamicFields().GetValueDump(
          MpObjectReference::kFerryDeckMarker) != dump || ref->IsDeleted()) continue;
    if (found || !ref->IsFerryDeck(marker) || ref->GetBaseId() != baseId) {
      throw std::runtime_error("Ferry deck marker matches an unexpected reference");
    }
    found = id;
  }
  return found;
}

void WorldState::CleanupFerryDecks(const std::string& markerPrefix)
{
  std::vector<std::shared_ptr<MpForm>> expired;
  for (const auto& [id, form] : forms) {
    auto* ref = form->AsObjectReference();
    if (!ref || ref->IsDeleted()) continue;
    const auto value = nlohmann::json::parse(ref->GetDynamicFields().GetValueDump(
      MpObjectReference::kFerryDeckMarker), nullptr, false);
    if (!value.is_string()) continue;
    const auto marker = value.get<std::string>();
    if (marker.starts_with(markerPrefix) && ref->IsFerryDeck(marker)) expired.push_back(form);
  }
  for (const auto& form : expired) {
    auto* ref = form->AsObjectReference();
    ref->Disable();
    ref->Delete();
  }
}

void WorldState::EnsureTickAllowed() const
{
  if (pImpl->completionPhase != Impl::CompletionPhase::Active) {
    pImpl->saveStorageFailed = true;
    throw std::runtime_error("Cannot tick gameplay after terminal completion begins");
  }
  if (pImpl->saveStoragePumping) {
    pImpl->saveStorageFailed = true;
    throw std::runtime_error("Cannot tick the world during a save pump");
  }
}

void WorldState::Tick()
{
  EnsureTickAllowed();
  const auto now = std::chrono::system_clock::now();
  TickSaveStorage(now);
  TickTimers(now);
}

void WorldState::LoadChangeForm(const MpChangeForm& changeForm,
                                const FormCallbacks& callbacks)
{
  SavingSuspension loading(pImpl->formLoadingInProgress, true);

  // THORNSWOOD (Thornswood #8377). A quest's state, which the quests take
  // back when the world starts them (Quests::StartQuests).
  if (changeForm.recType == MpChangeForm::QUST) {
    if (!changeForm.quest) {
      throw std::runtime_error("Quest ChangeForm " +
                               changeForm.formDesc.ToString() +
                               " has no quest state");
    }
    GetQuests().LoadSaved(changeForm.formDesc.ToFormId(espmFiles),
                          *changeForm.quest);
    return;
  }

  std::unique_ptr<MpObjectReference> form;

  const auto baseId = changeForm.baseDesc.ToFormId(espmFiles);
  const auto formId = changeForm.formDesc.ToFormId(espmFiles);

  // Thornswood #8404: the items with their own reference this form holds.
  for (auto itemRefId : changeForm.inv.References()) {
    SetItemHolder(itemRefId, formId);
  }
  // And one lying in the world: picking it up gives it back as itself.
  if (changeForm.pickupExtra && changeForm.pickupExtra->reference == formId &&
      !changeForm.isDisabled && !changeForm.isDeleted) {
    SetItemHolder(formId, 0);
  }

  std::string baseType = "STAT";
  if (espm) {
    const auto rec = espm->GetBrowser().LookupById(baseId).rec;

    if (!rec) {
      spdlog::warn("Skipping ChangeForm {:x}: unable to find base record {:x}",
                   formId, baseId);
      KeepUnreadableChangeForm(formId, changeForm.profileId);
      return;
    }
    baseType = rec->GetType().ToString();
  }

  if (espm) {
    if (!changeForm.appearanceDump.empty()) {
      simdjson::dom::parser p;
      auto res = p.parse(changeForm.appearanceDump);
      if (res.error()) {
        spdlog::warn(
          "Skipping ChangeForm {:x}: unable to parse appearanceDump", formId);
        KeepUnreadableChangeForm(formId, changeForm.profileId);
        return;
      }

      Appearance appearance;
      try {
        appearance = Appearance::FromJson(res.value());
      } catch (std::exception& e) {
        spdlog::warn("Skipping ChangeForm {:x}: Appearance::FromJson failed "
                     "on appearanceDump: {}",
                     formId, e.what());
        KeepUnreadableChangeForm(formId, changeForm.profileId);
        return;
      }

      if (!IsLoadedRace(appearance.raceId)) {
        spdlog::warn("Skipping ChangeForm {:x}: bad raceId {:x} in "
                     "appearanceDump",
                     formId, appearance.raceId);
        KeepUnreadableChangeForm(formId, changeForm.profileId);
        return;
      }
    }
  }

  if (formId < 0xff000000) {
    // An asynchronous save can arrive after population policy is installed.
    // It must not restore enabled state or client ownership on a cut identity.
    if (pImpl->npcPlacementExclusions.count(formId)) return;
    auto it = forms.find(formId);
    if (it != forms.end()) {
      auto refr = std::dynamic_pointer_cast<MpObjectReference>(it->second);
      if (refr) {
        refr->ApplyChangeForm(changeForm);
      }
    } else {
      pImpl->changeFormsForDeferredLoad[formId] = changeForm;
      ForgetAllFormsOf(formId);
    }
    return;
  }

  switch (changeForm.recType) {
    case MpChangeForm::ACHR:
      form.reset(new MpActor(LocationalData(), callbacks, baseId));
      break;
    case MpChangeForm::REFR:
      form.reset(new MpObjectReference(LocationalData(), callbacks, baseId,
                                       baseType.data()));
      break;
    default:
      throw std::runtime_error("Unknown ChangeForm type: " +
                               std::to_string(changeForm.recType));
  }

  AddForm(std::move(form), formId, false, &changeForm);
}

void WorldState::RequestReloot(MpObjectReference& ref,
                               std::chrono::system_clock::duration time)
{
  auto refPtr = &ref;

  std::optional<Viet::Promise<Viet::Void>> timer;

  constexpr auto kEpsilon = std::chrono::milliseconds(1);

  for (auto& entry : pImpl->relootTimeForTypes) {
    auto diff = entry.time - time;
    if (diff < kEpsilon && diff > -kEpsilon) {
      timer = entry.timer.SetTimer(time, nullptr);
      break;
    }
  }

  if (timer == std::nullopt) {
    timer = SetTimer(time);
  }

  timer->Then([this, refPtr, formId = ref.GetFormId()](Viet::Void) {
    auto& form = LookupFormById(formId);
    auto reference = form->AsObjectReference();
    // Check if the reference is still the same, not re-created with the same
    // id for example
    if (reference && reference == refPtr) {
      reference->DoReloot();
    }
  });
}

void WorldState::RequestSave(MpObjectReference& ref)
{
  if (pImpl->formLoadingInProgress) {
    return;
  }

  auto idx = ref.GetIdx();

  [[unlikely]] if (idx == FormIndex::g_invalidIdx) {
    return spdlog::error("RequestSave {:x} - Invalid index", ref.GetFormId());
  }

  auto current = forms.find(ref.GetFormId());
  SaveOrigin origin;
  if (current != forms.end() && current->second.get() == &ref) origin = current->second;
  else {
    for (auto it = pImpl->initializingForms.rbegin(); it != pImpl->initializingForms.rend(); ++it) {
      if (it->lock().get() == &ref) { origin = *it; break; }
    }
  }
  QueueChangeForm(pImpl->pendingChanges, ref.GetChangeForm(), std::move(origin));
}

bool WorldState::RequestPreparedSave(MpObjectReference& ref,
                                     MpChangeForm&& snapshot)
{
  const auto current = forms.find(ref.GetFormId());
  const auto idx = ref.GetIdx();
  if (pImpl->formLoadingInProgress ||
      idx == FormIndex::g_invalidIdx || current == forms.end() ||
      current->second.get() != &ref ||
      snapshot.formDesc != FormDesc::FromFormId(ref.GetFormId(), espmFiles)) return false;

  QueueChangeForm(pImpl->pendingChanges, std::move(snapshot), current->second);
  return true;
}

namespace {
// Thornswood #5814. Each prepared node replaces whatever its reference had
// queued, the way QueueChangeForm replaces it. A lookup compares FormDescs,
// which no longer copy (FormDesc.h), erasing frees a node, and inserting a
// node that is already made allocates nothing, so this cannot fail partway.
void InsertPreparedSaves(PendingChanges& pending,
                         std::vector<PendingChanges::node_type>& nodes) noexcept
{
  for (auto& node : nodes) {
    const auto found = pending.find(node.key());
    if (found != pending.end()) {
      pending.erase(found);
    }
    pending.insert(std::move(node));
  }
}
}

bool WorldState::RequestPreparedSavesTogether(
  std::vector<std::pair<MpObjectReference*, MpChangeForm>>&& prepared)
{
  if (pImpl->formLoadingInProgress) {
    return false;
  }
  for (size_t i = 0; i < prepared.size(); ++i) {
    for (size_t j = i + 1; j < prepared.size(); ++j) {
      if (prepared[i].first == prepared[j].first ||
          prepared[i].second.formDesc == prepared[j].second.formDesc) {
        throw std::runtime_error(
          "RequestPreparedSavesTogether - two snapshots of one reference");
      }
    }
  }
  std::vector<PendingChanges::node_type> nodes;
  nodes.reserve(prepared.size());
  for (auto& [ref, snapshot] : prepared) {
    const auto current = forms.find(ref->GetFormId());
    if (ref->GetIdx() == FormIndex::g_invalidIdx || current == forms.end() ||
        current->second.get() != ref ||
        snapshot.formDesc != FormDesc::FromFormId(ref->GetFormId(), espmFiles)) {
      return false;
    }
    // Each entry is made in a map of its own and taken out of it as a node,
    // so every allocation happens here, before anything is queued.
    PendingChanges staging;
    const auto identity = snapshot.formDesc;
    staging.emplace(identity, PendingSave{ std::move(snapshot), current->second });
    nodes.push_back(staging.extract(staging.begin()));
  }
  InsertPreparedSaves(pImpl->pendingChanges, nodes);
  return true;
}

void WorldState::RequestQuestSave(MpChangeForm&& snapshot)
{
  if (snapshot.recType != MpChangeForm::QUST || !snapshot.quest) {
    throw std::runtime_error("RequestQuestSave - " +
                             snapshot.formDesc.ToString() +
                             " is not a quest's state");
  }
  // No form owns it: the save batch's receipts and merchant transfers,
  // which read the origin, are an actor's.
  QueueChangeForm(pImpl->pendingChanges, std::move(snapshot), SaveOrigin());
}

const std::shared_ptr<MpForm>& WorldState::LookupFormById(
  uint32_t formId, std::stringstream* optionalOutTrace)
{
  return LookupOrLoadForm(formId, optionalOutTrace, FormAsk::ById);
}

const std::shared_ptr<MpForm>& WorldState::LookupFormForScript(
  uint32_t formId, std::stringstream* optionalOutTrace)
{
  return LookupOrLoadForm(formId, optionalOutTrace, FormAsk::ByScript);
}

const std::shared_ptr<MpForm>& WorldState::LookupOrLoadForm(
  uint32_t formId, std::stringstream* optionalOutTrace, FormAsk ask)
{
  static const std::shared_ptr<MpForm> kNullForm;

  if (optionalOutTrace) {
    *optionalOutTrace << "searching for " << std::hex << formId << std::endl;
  }

  auto it = forms.find(formId);
  if (it == forms.end()) {
    if (formId < 0xff000000) {
      if (LoadForm(formId, optionalOutTrace, ask)) {
        it = forms.find(formId);
        if (it != forms.end()) {
          if (optionalOutTrace) {
            *optionalOutTrace << "found after successful LoadForm" << std::hex
                              << formId << std::endl;
          }
          return it->second;
        }
        if (optionalOutTrace) {
          *optionalOutTrace << "not found after successful LoadForm"
                            << std::hex << formId << std::endl;
        }
        return kNullForm;
      } else {
        if (optionalOutTrace) {
          *optionalOutTrace << "LoadForm returned false " << std::hex << formId
                            << std::endl;
        }
      }
    }
    if (optionalOutTrace) {
      *optionalOutTrace << "not found " << std::hex << formId << std::endl;
    }
    return kNullForm;
  }

  if (optionalOutTrace) {
    *optionalOutTrace << "found " << std::hex << formId << std::endl;
  }
  return it->second;
}

const MpChangeForm* WorldState::FindDeferredChangeForm(uint32_t formId) const
{
  auto it = pImpl->changeFormsForDeferredLoad.find(formId);
  return it == pImpl->changeFormsForDeferredLoad.end() ? nullptr : &it->second;
}

const std::shared_ptr<MpForm>& WorldState::LookupFormByIdNoLoad(
  uint32_t formId)
{
  static const std::shared_ptr<MpForm> kNullForm;

  auto it = forms.find(formId);
  if (it == forms.end()) {
    return kNullForm;
  }

  return it->second;
}

bool WorldState::AttachEspmRecord(const espm::CombineBrowser& br,
                                  const espm::RecordHeader* record,
                                  const espm::IdMapping& mapping,
                                  std::stringstream* optionalOutTrace,
                                  FormAsk ask)
{
  auto& cache = GetEspmCache();
  // this place is a hotpath.
  // we want to use reinterpret_cast<> instead of espm::Convert<>
  // in order to reduce amount of generated assembly code
  auto* refr = reinterpret_cast<const espm::REFR*>(record);
  auto data = refr->GetData(cache);

  uint32_t baseId = espm::utils::GetMappedId(data.baseId, mapping);
  espm::LookupResult base = br.LookupById(baseId);
  if (!base.rec) {
    logger->info("baseId {} {}", baseId, static_cast<const void*>(base.rec));
    if (optionalOutTrace) {
      *optionalOutTrace << fmt::format(
        "AttachEspmRecord - base record not found {:x} \n", baseId);
    }
    return false;
  }

  espm::Type t = base.rec->GetType();
  bool isNpc = t == "NPC_";
  bool isFurniture = t == "FURN";
  bool isActivator = t == "ACTI";
  bool isDoor = t == "DOOR";
  bool isContainer = t == "CONT";
  bool isFlor = t == "FLOR" &&
    reinterpret_cast<const espm::FLOR*>(base.rec)->GetData(cache).resultItem;
  bool isTree = t == "TREE" &&
    reinterpret_cast<const espm::TREE*>(base.rec)->GetData(cache).resultItem;

  // THORNSWOOD (Thornswood #8771). A static or a moving static whose place
  // carries a script and names what activates it is part of a lever's or a
  // trigger's work: Shroud Hearth's toggle marker, the puzzle marker of
  // Harmugstahl's four levers, the gears of Blackreach's elevator, Nchardak's
  // waterfalls. The server has to have made it for the press to reach it.
  bool activatedStatic = false;
  if ((t == "STAT" || t == "MSTT") && !data.activationParents.empty()) {
    espm::ScriptData scripts;
    record->GetScriptData(&scripts, cache);
    activatedStatic = std::any_of(
      scripts.scripts.begin(), scripts.scripts.end(),
      [](const espm::Script& script) { return !script.IsRemoved(); });
  }
  const bool serverMakes = isFurniture || isActivator ||
    espm::utils::IsItem(t) || isDoor || isContainer || isFlor || isTree ||
    activatedStatic;
  const uint32_t formId = espm::utils::GetMappedId(record->GetId(), mapping);

  // THORNSWOOD (Thornswood #8917). Noted for a static too: the server does
  // not make it, but the games near it have to hear of its parent's switch.
  // An actor is left out: which NPCs stand in the world is the server's own
  // decision (serverMadeNpcPlacements), not a marker's.
  if (data.enableParentId && !isNpc &&
      !(refr->GetFlags() & 0x20 /* deleted */)) {
    NoteEnableParent(
      formId, serverMakes,
      espm::utils::GetMappedId(GetWorldOrCell(br, record), mapping));
  }

  // THORNSWOOD (Thornswood #8917). A script's marker, wall, beam or sound,
  // and one a script switched before a restart.
  if (!isNpc && !serverMakes && ask != FormAsk::ByScript &&
      pImpl->changeFormsForDeferredLoad.count(formId) == 0) {
    if (optionalOutTrace) {
      *optionalOutTrace << fmt::format(
        "AttachEspmRecord - the server skips base type {} \n", t.ToString());
    }
    return false;
  }

  bool startsDead = false;
  if (isNpc) {
    auto* achr = reinterpret_cast<const espm::ACHR*>(record);
    startsDead = achr->StartsDead();
    if (startsDead) {
      if (optionalOutTrace) {
        *optionalOutTrace << fmt::format(
          "AttachEspmRecord - the server skips dead actors\n");
      }
      return false; // TODO: Load dead references
    }
  }

  enum
  {
    InitiallyDisabled = 0x800,
    DeletedRecord = 0x20
  };

  // THORNSWOOD (Thornswood #8886). A kept NPC's placed actor is switched off
  // in its plugin, so nobody's own game draws or runs the plugin's copy, and
  // the server makes it all the same: its copy is the only one, and each
  // game switches the placed reference on when the server's copy reaches it.
  const bool serverMade =
    isNpc && pImpl->serverMadeNpcPlacements.count(formId) > 0;

  // THORNSWOOD (Thornswood #8917). A reference placed initially disabled was
  // never made, so a script on the server that enables one (the Bleak Falls
  // oil pool's TrapOilPool enables its torch light 0xb8717 as it burns)
  // found no object and nobody saw it come on. It is made now, starting
  // disabled as its plugin places it, when something asks for it by id or
  // it has a saved change form (one a script enabled before a restart), or
  // when the enable parent it follows was switched so that it shows.
  // Cells streaming in around a person still leave the rest out: every
  // person's own game already holds them disabled. An actor placed
  // initially disabled is still made only as a server-made placement.
  // THORNSWOOD (Thornswood #9964). One that follows an enable parent placed
  // off is off just the same, though its own record does not say so: an
  // unbought house's furniture is placed like that.
  const bool initiallyDisabled = (refr->GetFlags() & InitiallyDisabled) != 0 ||
    (data.enableParentId && !isNpc && IsPlacedDisabled(formId));
  const bool heldDisabled = initiallyDisabled && !isNpc &&
    (ask != FormAsk::Stream ||
     pImpl->changeFormsForDeferredLoad.count(formId) > 0 ||
     !IsDisabledNow(formId));
  if (initiallyDisabled && !serverMade && !heldDisabled) {
    if (optionalOutTrace) {
      *optionalOutTrace << fmt::format(
        "AttachEspmRecord - the server skips initially disabled references\n");
    }
    return false;
  }

  if (refr->GetFlags() & DeletedRecord) {
    if (optionalOutTrace) {
      *optionalOutTrace << fmt::format(
        "AttachEspmRecord - the server skips deleted references\n");
    }
    return false;
  }

  if (!npcEnabled && isNpc) {
    if (optionalOutTrace) {
      *optionalOutTrace << fmt::format(
        "AttachEspmRecord - the server skips npcs: npcEnabled = false\n");
    }
    return false;
  }

  if (isNpc) {
    if (NpcSourceFilesOverriden() && !IsNpcAllowed(formId)) {
      spdlog::trace("Skip NPC loading, it is not allowed. refrId {:#x}",
                    formId);
      if (optionalOutTrace) {
        *optionalOutTrace
          << fmt::format("Skip NPC loading, it is not allowed. refrId {:#x}",
                         formId)
          << std::endl;
      }
      return false;
    }
    auto npcData =
      reinterpret_cast<const espm::NPC_*>(base.rec)->GetData(cache);

    // THORNSWOOD. Was unconditional. Now a setting, npcAllowEssential.
    if (!npcAllowEssential &&
        (npcData.isEssential || npcData.isProtected || npcData.isUnique)) {
      if (optionalOutTrace) {
        *optionalOutTrace << fmt::format("Skip NPC due to its flags")
                          << std::endl;
      }
      return false;
    }

    // THORNSWOOD. Was unconditional. Now a setting, npcAllowCrimeFaction.
    // Every guard and most townsfolk are in a crime faction, so this gate on
    // its own empties the holds.
    if (!npcAllowCrimeFaction) {
      enum class ListType : uint32_t
      {
        CrimeFactionsList = 0x26953
      };

      auto factionBaseId = static_cast<std::underlying_type_t<ListType>>(
        ListType::CrimeFactionsList);
      espm::LookupResult res = br.LookupById(factionBaseId);
      auto* formList = reinterpret_cast<const espm::FLST*>(res.rec);
      std::vector<uint32_t> factionFormIds = formList->GetData(cache).formIds;
      for (auto& factionFormId : factionFormIds) {
        factionFormId = res.ToGlobalId(factionFormId);
      }

      for (auto fact : npcData.factions) {
        auto it = std::find(factionFormIds.begin(), factionFormIds.end(),
                            base.ToGlobalId(fact.formId));
        if (it != factionFormIds.end()) {
          logger->info("Skipping actor {:#x} because it's in faction {:#x}",
                       record->GetId(), *it);
          if (optionalOutTrace) {
            *optionalOutTrace << fmt::format("Skip NPC due to faction")
                              << std::endl;
          }
          return false;
        }
      }
    }

    const int kPcLevel = 0; // Shouldn't mean much to races

    // May be not exact the same template chain as it would be in MpActor
    // but it's ok for this check
    std::vector<uint32_t> evaluateChainResult =
      LeveledListUtils::EvaluateTemplateChain(br, base, kPcLevel,
                                              &scriptAddedForms);
    std::vector<FormDesc> templateChain(evaluateChainResult.size());
    std::transform(evaluateChainResult.begin(), evaluateChainResult.end(),
                   templateChain.begin(), [&](uint32_t formId) {
                     return FormDesc::FromFormId(formId, this->espmFiles);
                   });

    uint32_t race = EvaluateTemplate<espm::NPC_::UseTraits>(
      this, baseId, templateChain,
      [&](const auto& npcLookupResult, const auto& npcData) {
        return npcLookupResult.ToGlobalId(npcData.race);
      });

    bool isBanned = std::find(bannedEspmCharacterRaceIds.begin(),
                              bannedEspmCharacterRaceIds.end(),
                              race) != bannedEspmCharacterRaceIds.end();
    if (isBanned) {
      logger->info("Skipping actor {:#x} because it has banned race {:#x}",
                   record->GetId(), race);
      if (optionalOutTrace) {
        *optionalOutTrace << fmt::format("Skip NPC due to banned race")
                          << std::endl;
      }
      return false;
    }
  }

  auto locationalData = data.loc;

  uint32_t worldOrCell =
    espm::utils::GetMappedId(GetWorldOrCell(br, record), mapping);
  if (!worldOrCell) {
    logger->error("Anomaly: refr without world/cell");
    if (optionalOutTrace) {
      *optionalOutTrace << fmt::format("Anomaly: refr without world/cell")
                        << std::endl;
    }
    return false;
  }

  if (isNpc && NpcSourceFilesOverriden()) {
    bool isInterior = false, isExterior = false,
         spawnInInterior = defaultSetting.spawnInInterior,
         spawnInExterior = defaultSetting.spawnInExterior;
    espm::LookupResult res = br.LookupById(worldOrCell);
    auto* cellRecord = espm::Convert<espm::CELL>(res.rec);
    if (cellRecord) {
      isInterior = true;
    }
    auto* worldRecord = espm::Convert<espm::WRLD>(res.rec);
    if (worldRecord) {
      isExterior = true;
    }
    const auto npcFileIdx = GetFileIdx(formId);
    if (!npcFileIdx) {
      spdlog::error("No loaded plugin owns the NPC's formId {:#x}, espmFiles "
                    "size: {}",
                    formId, espmFiles.size());
      if (optionalOutTrace) {
        *optionalOutTrace
          << fmt::format("No loaded plugin owns the NPC's formId {:#x}, "
                         "espmFiles size: {}",
                         formId, espmFiles.size())
          << std::endl;
      }
      return false;
    }
    auto it = npcSettings.find(espmFiles[*npcFileIdx]);
    if (it != npcSettings.end()) {
      spawnInInterior = it->second.spawnInInterior;
      spawnInExterior = it->second.spawnInExterior;
      spdlog::trace(
        "found npc setting spawnInInterior: {}, spawnInExterior: {}",
        spawnInInterior, spawnInExterior);
    } else {
      spdlog::trace("npc setting has not been found. Use default "
                    "spawnInInterior: {} and spawnInExterior: {}",
                    spawnInInterior, spawnInExterior);
    }

    if (spawnInInterior && isInterior || spawnInExterior && isExterior) {
    }

    if ((!spawnInInterior || !isInterior) &&
        (!spawnInExterior || !isExterior)) {
      spdlog::trace(
        "Unable to spawn npc because of "
        "rules applied in server settings: spawnInInterior={}, "
        "spawnInExterior={}, NPC location: exterior={}, interior={}",
        spawnInInterior, spawnInExterior, isExterior, isInterior);
      if (optionalOutTrace) {
        *optionalOutTrace
          << fmt::format(
               "Unable to spawn npc because of "
               "rules applied in server settings: spawnInInterior={}, "
               "spawnInExterior={}, NPC location: exterior={}, interior={}",
               spawnInInterior, spawnInExterior, isExterior, isInterior)
          << std::endl;
      }
      return false;
    }
  }

  if (!locationalData) {
    logger->error("Anomaly: refr without locationalData");
    if (optionalOutTrace) {
      *optionalOutTrace << fmt::format("Anomaly: refr without locationalData")
                        << std::endl;
    }
    return false;
  }

  // THORNSWOOD (Thornswood #9077). Only a volume the game fires
  // OnTriggerEnter for when a person walks in is a trigger here. The rest
  // (a bookshelf's or a mannequin's click volume on L_NONCOLLIDABLE, a dead
  // body zone, a primitive on furniture or a container) never was one.
  if ((data.boundsDiv2 || isActivator) && !pImpl->personTriggerLayers) {
    pImpl->personTriggerLayers = Primitive::PersonTriggerLayers(br);
  }
  std::optional<NiPoint3> primitiveBoundsDiv2;
  auto primitiveShape = static_cast<Primitive::Shape>(data.primitiveType);
  std::vector<Primitive::ModelTrigger> modelTriggers;
  if (data.boundsDiv2 &&
      Primitive::FiresForPeople(t, data.collisionLayer,
                                *pImpl->personTriggerLayers)) {
    primitiveBoundsDiv2 =
      NiPoint3(data.boundsDiv2[0], data.boundsDiv2[1], data.boundsDiv2[2]);
  } else if (!data.boundsDiv2 && isActivator) {
    // THORNSWOOD (Thornswood #8991). A pressure plate or a tripwire has no
    // XPRM: its trigger is a phantom in its model, and the game fires
    // OnTriggerEnter from that when a person steps on it. Before this the
    // server made no trigger for it, so its PressurePlate or Tripwire
    // script never heard anybody and the trap it sets off never went.
    const auto model =
      reinterpret_cast<const espm::ACTI*>(base.rec)->GetData(cache).model;
    for (const auto& trigger : Primitive::ModelTriggersOf(model)) {
      if (Primitive::FiresForPeople(t, trigger.layer,
                                    *pImpl->personTriggerLayers)) {
        modelTriggers.push_back(trigger.Scaled(data.scale));
      }
    }
  }

  auto typeStr = t.ToString();
  std::unique_ptr<MpForm> form;
  LocationalData formLocationalData = {
    LocationalDataUtils::GetPos(locationalData),
    LocationalDataUtils::GetRot(locationalData),
    FormDesc::FromFormId(worldOrCell, espmFiles)
  };

  MpChangeFormREFR* changeForm = nullptr;
  if (!isNpc) {
    auto placed = std::make_unique<MpObjectReference>(
      formLocationalData, formCallbacksFactory(), baseId, typeStr.data(),
      primitiveBoundsDiv2, primitiveShape);
    if (!modelTriggers.empty()) {
      placed->SetModelTriggers(modelTriggers);
    }
    if (heldDisabled) {
      placed->PrepareInitiallyDisabled();
    }
    form = std::move(placed);
  } else {
    form.reset(
      new MpActor(formLocationalData, formCallbacksFactory(), baseId));
  }
  AddForm(std::move(form), formId, true, changeForm);

  // Do not TriggerFormInitEvent here, doing it later after changeForm apply

  if (optionalOutTrace) {
    *optionalOutTrace << fmt::format("AttachEspmRecord returned true")
                      << std::endl;
  }
  return true;
}

bool WorldState::LoadForm(uint32_t formId, std::stringstream* optionalOutTrace,
                          FormAsk ask)
{
  if (pImpl->npcPlacementExclusions.count(formId)) return false;
  // Chunk discovery can revisit preloaded references and plugin overrides.
  // Reattaching one allocates an index for a duplicate that AddForm discards,
  // leaving an abandoned index and a dangling entry in the lookup cache.
  if (forms.find(formId) != forms.end()) {
    return true;
  }
  if (!pImpl->loadingForms.insert(formId).second) {
    return false;
  }
  auto loadingForm = std::make_pair(&pImpl->loadingForms, formId);
  Viet::ScopedTask<decltype(loadingForm)> noLongerLoading(
    [](decltype(loadingForm)& value) { value.first->erase(value.second); },
    loadingForm);

  ANTIGO_CONTEXT_INIT(ctx);
  ctx.AddUnsigned(formId);

  auto& br = GetEspm().GetBrowser();

  auto lookupRes = br.LookupById(formId);

  if (!lookupRes.rec) {
    return false;
  }

  auto mapping = br.GetCombMapping(lookupRes.fileIdx);

  SavingSuspension loading(pImpl->formLoadingInProgress,
                           pImpl->changeFormsForDeferredLoad.count(formId) != 0);

  bool attached =
    AttachEspmRecord(br, lookupRes.rec, *mapping, optionalOutTrace, ask);
  if (optionalOutTrace) {
    *optionalOutTrace << "AttachEspmRecord " << (attached ? "true" : "false")
                      << std::endl;
  }

  if (!attached) {
    pImpl->attachEspmRecordFailures.push_back(formId);
    ForgetAllFormsOf(formId);
  }

  if (attached) {
    if (ask != FormAsk::Stream) {
      // Thornswood #8917. A reference the cells streaming in left out (one
      // placed initially disabled) is made when asked for by id, and is no
      // failure any more: GetAllForms lists it again.
      auto& failures = pImpl->attachEspmRecordFailures;
      failures.erase(std::remove(failures.begin(), failures.end(), formId),
                     failures.end());
      ForgetAllFormsOf(formId);
    }
    auto& refr = GetFormAt<MpObjectReference>(formId);
    auto it = pImpl->changeFormsForDeferredLoad.find(formId);
    const auto disabledByParent =
      refr.AsActor() || !pImpl->enableParents.FindParent(formId)
      ? std::nullopt
      : ReadEnableState(formId).byParent;
    if (it != pImpl->changeFormsForDeferredLoad.end()) {
      auto copy = it->second; // crashes without copying
      // THORNSWOOD (Thornswood #9964). Its parent says whether it is on, not
      // a save from before the parent was switched.
      copy.isDisabled = disabledByParent.value_or(copy.isDisabled);
      refr.ApplyChangeForm(copy);
    }

    // THORNSWOOD (Thornswood #8917). Its enable parent was switched while
    // this one was not here, or there is no save to say so. Not saved: the
    // parent's own save says it.
    if (disabledByParent && *disabledByParent != refr.IsDisabled()) {
      SavingSuspension following(pImpl->formLoadingInProgress, true);
      *disabledByParent ? refr.Disable() : refr.Enable();
    }

    refr.ForceSubscriptionsUpdate();
  }

  return attached;
}

void WorldState::DetachWhenNobodyNear(uint32_t formId)
{
  pImpl->nobodyNear.push_back(formId);
  if (pImpl->nobodyNear.size() > 1) {
    return;
  }
  SetTimer(std::chrono::seconds(0)).Then([this](Viet::Void) {
    for (const uint32_t id : std::exchange(pImpl->nobodyNear, {})) {
      const auto form = LookupFormByIdNoLoad(id);
      if (const auto refr = form ? form->AsObjectReference() : nullptr) {
        refr->DetachIfNobodyNear();
      }
    }
  });
}

// The parents of the reference, nearest first, each with whether the one
// before it follows it the other way round. Records that name each other in a
// ring end it.
std::vector<EnableParents::ParentOf> WorldState::ReadEnableParents(
  uint32_t formId) const
{
  constexpr uint32_t kDeleted = 0x20;
  std::vector<EnableParents::ParentOf> res;
  std::set<uint32_t> walked = { formId };
  auto& br = espm->GetBrowser();
  auto& cache = *espmCache;
  while (true) {
    const auto placed = br.LookupById(formId);
    // An actor's placed record (ACHR) follows a parent the same way.
    if (!placed.rec ||
        (placed.rec->GetType() != espm::REFR::kType &&
         placed.rec->GetType() != espm::ACHR::kType)) {
      return res;
    }
    const auto data =
      reinterpret_cast<const espm::REFR*>(placed.rec)->GetData(cache);
    if (!data.enableParentId) {
      return res;
    }
    const uint32_t parentId = placed.ToGlobalId(data.enableParentId);
    const auto parent = br.LookupById(parentId);
    if (!parent.rec || (parent.rec->GetFlags() & kDeleted) ||
        !walked.insert(parentId).second) {
      return res;
    }
    res.push_back({ parentId, data.enableParentOpposite });
    formId = parentId;
  }
}

// THORNSWOOD (Thornswood #9964). Whether a reference is on is read from the
// top of its chain of enable parents down: one that follows a hidden parent
// is hidden, whatever its own record says. Bethesda leaves the flag off most
// of them, the furniture of a house nobody bought among them.
WorldState::EnableState WorldState::ReadEnableState(uint32_t formId) const
{
  constexpr uint32_t kInitiallyDisabled = 0x800;
  EnableState state;
  if (!espm || formId >= 0xff000000) {
    return state;
  }
  const auto parents = ReadEnableParents(formId);
  for (size_t i = parents.size() + 1; i-- > 0;) {
    const uint32_t id = i ? parents[i - 1].formId : formId;
    const auto placed = espm->GetBrowser().LookupById(id);
    const bool isActor =
      placed.rec && placed.rec->GetType() == espm::ACHR::kType;
    // Off in its plugin only so that nobody's game runs the plugin's copy:
    // each game switches it on for the server's (Thornswood #8886).
    const bool flagged = placed.rec &&
      (placed.rec->GetFlags() & kInitiallyDisabled) &&
      !(isActor && pImpl->serverMadeNpcPlacements.count(id));

    if (i == parents.size()) {
      state = { flagged, flagged, std::nullopt };
    } else {
      const auto& parent = parents[i];
      const bool placedOff = state.placed != parent.opposite;
      const bool off = state.now != parent.opposite;
      state.byParent = std::nullopt;
      if (off) {
        state.byParent = true;
      } else if (placedOff ||
                 pImpl->enableParents.WasSwitched(parent.formId)) {
        state.byParent = false;
      }
      state.placed = flagged || placedOff;
      state.now = state.byParent.value_or(state.placed);
    }
    if (isActor) {
      state.now = state.placed;
      continue;
    }
    const auto form = forms.find(id);
    const auto refr =
      form == forms.end() ? nullptr : form->second->AsObjectReference();
    if (refr) {
      state.now = refr->IsDisabled();
    } else if (const auto saved = FindDeferredChangeForm(id);
               saved && !state.byParent) {
      state.now = saved->isDisabled;
    }
  }
  return state;
}

size_t WorldState::PutRoomsBack(const std::vector<uint32_t>& cellsOrWorlds,
                                const std::vector<uint32_t>& questIds)
{
  const std::set<uint32_t> rooms(cellsOrWorlds.begin(), cellsOrWorlds.end());
  const auto inRooms = [&](const FormDesc& cellOrWorld) {
    return rooms.count(cellOrWorld.ToFormId(espmFiles)) > 0;
  };

  std::vector<uint32_t> ids;
  for (const auto& [formId, form] : forms) {
    const auto refr = form ? form->AsObjectReference() : nullptr;
    if (!refr || !refr->HasRoomChanges() || !inRooms(refr->GetCellOrWorld())) {
      continue;
    }
    if (refr->IsAnybodyNear()) {
      throw std::runtime_error(fmt::format(
        "Somebody is near {:x}, so its room is not put back", formId));
    }
    ids.push_back(formId);
  }
  // Saved before a restart, and nobody has come near since.
  for (const auto& [formId, changeForm] : pImpl->changeFormsForDeferredLoad) {
    if (forms.count(formId) == 0 &&
        MpObjectReference::HasRoomChanges(changeForm) &&
        inRooms(changeForm.worldOrCellDesc)) {
      ids.push_back(formId);
    }
  }
  std::sort(ids.begin(), ids.end());

  std::vector<std::shared_ptr<QuestGameObject>> quests;
  for (const uint32_t questId : questIds) {
    auto quest = GetQuests().Get(questId);
    if (!quest) {
      throw std::runtime_error(
        fmt::format("{:x} is no quest, so no room is put back", questId));
    }
    quests.push_back(std::move(quest));
  }
  for (const auto& quest : quests) {
    quest->PutBack(rooms);
  }

  // All of them first: a script's OnReset may switch another of them.
  std::vector<uint32_t> putBack;
  for (const uint32_t id : ids) {
    const auto& form = LookupFormForScript(id);
    const auto refr = form ? form->AsObjectReference() : nullptr;
    if (refr && refr->HasRoomChanges()) {
      refr->PutBackAsPlaced();
      putBack.push_back(id);
    }
  }
  for (const char* eventName : { "OnInit", "OnReset" }) {
    for (const uint32_t id : putBack) {
      if (const auto& form = LookupFormByIdNoLoad(id)) {
        form->SendPapyrusEvent(eventName);
      }
    }
  }
  for (const auto& quest : quests) {
    if (quest->IsStartGameEnabled()) {
      quest->Start(nullptr);
    }
  }
  return putBack.size();
}

bool WorldState::IsPlacedDisabled(uint32_t formId) const
{
  return ReadEnableState(formId).placed;
}

bool WorldState::HasEnableParent(uint32_t formId) const
{
  return espm && formId < 0xff000000 && !ReadEnableParents(formId).empty();
}

bool WorldState::IsDisabledNow(uint32_t formId) const
{
  return ReadEnableState(formId).now;
}

void WorldState::NoteEnableParent(uint32_t childId, bool serverMakes,
                                  uint32_t cellOrWorld)
{
  const auto parents = ReadEnableParents(childId);
  // A parent a script switched before a restart is made with the first that
  // follows it, the topmost first: what is below it goes by it.
  for (auto parent = parents.rbegin(); parent != parents.rend(); ++parent) {
    if (forms.find(parent->formId) == forms.end() &&
        FindDeferredChangeForm(parent->formId)) {
      const auto state = ReadEnableState(parent->formId);
      if (state.now != state.placed) {
        LookupFormById(parent->formId);
      }
    }
  }

  auto& enableParents = pImpl->enableParents;
  for (size_t i = 0; i < parents.size(); ++i) {
    const auto& parent = parents[i];
    const EnableParents::Child child = { i ? parents[i - 1].formId : childId,
                                         parent.opposite,
                                         i == 0 && serverMakes };
    if (enableParents.Note(parent.formId, child, cellOrWorld) &&
        enableParents.WasSwitched(parent.formId)) {
      // The first of its children found in this place: who is here already
      // did not hear of the switch.
      for (auto person : GetPeopleIn(cellOrWorld)) {
        TellSwitchedEnableParent(*person, parent.formId);
      }
    }
  }
}

void WorldState::OnReferenceSwitched(MpObjectReference& refr)
{
  if (!espm || !refr.IsEspmForm() || refr.AsActor()) {
    return;
  }
  pImpl->enableParents.NoteSwitched(refr.GetFormId(),
                                    refr.GetCellOrWorld().ToFormId(espmFiles));
  SwitchEnableChildren(refr.GetFormId(), refr.IsDisabled());
}

void WorldState::SwitchEnableChildren(uint32_t parentId, bool parentDisabled)
{
  if (!pImpl->switchingEnableParents.insert(parentId).second) {
    return;
  }
  auto switching = std::make_pair(&pImpl->switchingEnableParents, parentId);
  Viet::ScopedTask<decltype(switching)> done(
    [](decltype(switching)& value) { value.first->erase(value.second); },
    switching);

  for (const auto& child : pImpl->enableParents.GetChildren(parentId)) {
    const bool disabled = parentDisabled != child.opposite;
    if (forms.find(child.formId) == forms.end()) {
      if (!disabled && child.serverMakes) {
        // Left out while it was off. LoadForm has it follow its parent.
        LookupFormById(child.formId);
      }
      // Not made, as most markers are not, but others may follow it in turn
      // (Thornswood #9964).
      if (forms.find(child.formId) == forms.end()) {
        SwitchEnableChildren(child.formId, disabled);
      }
      continue;
    }
    const auto childRefr = forms.at(child.formId)->AsObjectReference();
    if (childRefr && !childRefr->AsActor()) {
      disabled ? childRefr->Disable() : childRefr->Enable();
    }
  }
}

std::vector<MpActor*> WorldState::GetPeopleIn(uint32_t cellOrWorld) const
{
  std::vector<MpActor*> res;
  for (const auto& [profileId, actorIds] : actorIdByProfileId) {
    for (const uint32_t actorId : actorIds) {
      const auto it = forms.find(actorId);
      const auto actor = it == forms.end() ? nullptr : it->second->AsActor();
      if (actor && actor->GetUserId() != Networking::InvalidUserId &&
          actor->GetCellOrWorld().ToFormId(espmFiles) == cellOrWorld) {
        res.push_back(actor);
      }
    }
  }
  return res;
}

std::vector<MpActor*> WorldState::GetPeopleToTellOfSwitch(
  MpObjectReference& refr)
{
  auto res = refr.GetActorListeners();
  auto places = pImpl->enableParents.GetPlaces(refr.GetFormId());
  if (places.empty()) {
    return res;
  }
  places.insert(refr.GetCellOrWorld().ToFormId(espmFiles));
  for (const uint32_t place : places) {
    for (auto person : GetPeopleIn(place)) {
      if (std::find(res.begin(), res.end(), person) == res.end()) {
        res.push_back(person);
      }
    }
  }
  return res;
}

void WorldState::TellSwitchedEnableParents(MpActor& person,
                                           uint32_t cellOrWorld)
{
  for (const uint32_t parentId :
       pImpl->enableParents.GetSwitched(cellOrWorld)) {
    TellSwitchedEnableParent(person, parentId);
  }
}

void WorldState::TellSwitchedEnableParent(MpActor& person, uint32_t parentId)
{
  const auto& form = LookupFormByIdNoLoad(parentId);
  const auto refr = form ? form->AsObjectReference() : nullptr;
  // One that follows a parent itself goes with it in every game, which
  // refuses to switch it alone.
  if (!refr || HasEnableParent(parentId)) {
    return;
  }
  // Without the fade: it happened before they came.
  SpSnippet("ObjectReference", refr->IsDisabled() ? "Disable" : "Enable",
            { std::variant<bool, double, std::string, SpSnippetObjectArgument>(
              false) },
            parentId)
    .Execute(&person, SpSnippetMode::kNoReturnResult);
}

void WorldState::RememberInventoryReceipt(MpObjectReference& ref)
{
  auto actor = ref.AsActor();
  if (!actor || actor->GetProfileId() <= 0) {
    throw std::runtime_error("Inventory receipts require a human profile");
  }
  auto key = Impl::ReceiptKey{ref.GetChangeForm().formDesc, actor->GetProfileId()};
  auto existing = pImpl->savedInventoryReceipts.find(key);
  if (existing != pImpl->savedInventoryReceipts.end() &&
      existing->second.form.lock().get() == &ref) {
    return;
  }
  pImpl->savedInventoryReceipts[key] = {
    ref.GetInventoryReceiptDump(), forms.at(ref.GetFormId())
  };
}

void WorldState::ForgetInventoryReceipt(MpObjectReference& ref)
{
  for (auto it = pImpl->savedInventoryReceipts.begin();
       it != pImpl->savedInventoryReceipts.end();) {
    auto form = it->second.form.lock();
    if (!form || form.get() == &ref) {
      it = pImpl->savedInventoryReceipts.erase(it);
    } else {
      ++it;
    }
  }
}


MerchantTransferController& WorldState::GetMerchantTransfers()
{
  if (!pImpl->merchantTransfers) {
    pImpl->merchantTransfers = std::make_shared<MerchantTransferController>(*this);
  }
  pImpl->merchantTransfers->UseParentSavedReceipt(*this);
  return *pImpl->merchantTransfers;
}

std::string WorldState::GetSavedInventoryReceipt(MpObjectReference& ref)
{
  if (!pImpl->saveStorage) {
    throw std::runtime_error("Inventory save acknowledgement is unavailable");
  }
  RememberInventoryReceipt(ref);
  auto actor = ref.AsActor();
  auto key = Impl::ReceiptKey{ref.GetChangeForm().formDesc, actor->GetProfileId()};
  return pImpl->savedInventoryReceipts.at(key).dump;
}

void WorldState::CheckSaveCompletionProgress() const
{
  if (pImpl->completionPhase != Impl::CompletionPhase::Completing) return;
  if (pImpl->saveStorageFailed) {
    throw std::runtime_error("Terminal save completion observed a save failure");
  }
  if (std::chrono::steady_clock::now() >= *pImpl->completionDeadline) {
    throw std::runtime_error("Terminal save completion exceeded its deadline");
  }
}

WorldState::SaveCompletionResult WorldState::CompleteSavesForShutdown(uint32_t timeoutMs)
{
  // Only the immutable thread binding may be read before this check.
  if (std::this_thread::get_id() != pImpl->ownerThread) {
    throw std::runtime_error("Terminal save completion requires the world owner thread");
  }
  if (pImpl->completionPhase != Impl::CompletionPhase::Active) {
    if (pImpl->completionPhase == Impl::CompletionPhase::Completing) pImpl->saveStorageFailed = true;
    throw std::runtime_error("Terminal save completion is a one-shot operation");
  }
  if (timeoutMs == 0 || timeoutMs > 30000) {
    throw std::invalid_argument("Terminal save timeout must be between 1 and 30000 milliseconds");
  }
  if (!pImpl->saveStorage || pImpl->saveStoragePumping || pImpl->formLoadingInProgress ||
      pImpl->chunkLoadingInProgress || pImpl->saveStorageFailed) {
    throw std::runtime_error("World is not ready for terminal save completion");
  }
  // THORNSWOOD (Thornswood #8402). Script changes made since their object's
  // last event or call (a latent function that went on after it) are saved
  // with the rest.
  for (auto& [formId, form] : forms) {
    if (auto refr = form->AsObjectReference()) {
      refr->SaveScriptsIfChanged();
    }
  }
  if (pImpl->quests) {
    pImpl->quests->SaveAllScriptsIfChanged();
  }
  auto storage = pImpl->saveStorage;
  const bool durable = storage->SupportsDurableUpsert();
  pImpl->completionDeadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
  pImpl->completionPhase = Impl::CompletionPhase::Completing;
  Viet::ScopedTask<Impl::CompletionPhase> terminal([](Impl::CompletionPhase& phase) {
    if (phase == Impl::CompletionPhase::Completing) phase = Impl::CompletionPhase::Failed;
  }, pImpl->completionPhase);
  auto empty = [&] {
    return !pImpl->saveStorageBusy && !pImpl->activeSave &&
      pImpl->pendingChanges.empty() && pImpl->retryBatch.rows.empty();
  };
  // THORNSWOOD (Thornswood #10764). How many rows the stop had to write and
  // how long each batch of them took. A stop that ran out of time said only
  // that it had, so nobody could tell a long queue from a slow disk.
  auto queued = [&] {
    return pImpl->pendingChanges.size() + pImpl->retryBatch.rows.size();
  };
  // A batch left over from play can use the whole deadline without ever
  // reaching CountStopWrite. Keep its age separate from the time spent
  // stopping. Do not hold on to the batch or its snapshots after completion.
  auto activeRows = [&] {
    return pImpl->activeSave ? pImpl->activeSave->backup.rows.size() : size_t{ 0 };
  };
  auto activeAgeMs = [&](std::chrono::steady_clock::time_point now) {
    return pImpl->activeSave ? std::chrono::duration<double, std::milli>(
      now - pImpl->activeSave->submittedAt).count() : 0.0;
  };
  const auto began = std::chrono::steady_clock::now();
  const size_t activeAtStart = activeRows();
  const double ageAtStart = activeAgeMs(began);
  const size_t waitingAtStart = queued() + activeAtStart;
  auto tally = [&] {
    const auto& written = pImpl->stopWrites;
    const auto now = std::chrono::steady_clock::now();
    const double ms = std::chrono::duration<double, std::milli>(now - began).count();
    const size_t active = activeRows();
    const size_t left = queued();
    return fmt::format(
      "{} row(s) waiting when the stop began; {} batch(es) of {} row(s) "
      "written in {:.0f} ms{}; {} row(s) active at start for {:.0f} ms; "
      "{} row(s) active now for {:.0f} ms, {} queued; {} row(s) still waiting",
      waitingAtStart, written.batches, written.rows, ms,
      written.batches ? fmt::format(", the slowest {:.0f} ms for {} row(s)",
                                    written.slowestMs, written.slowestRows) : "",
      activeAtStart, ageAtStart, active, activeAgeMs(now), left, active + left);
  };
  try {
    while (true) {
      CheckSaveCompletionProgress();
      // No world tick, timer, packet or JavaScript work is dispatched here.
      TickSaveStorage({});
      CheckSaveCompletionProgress();
      if (empty()) {
        const bool settled = storage->IsSettled();
        // Settlement/capture cleanup can enqueue new accepted snapshots.
        CheckSaveCompletionProgress();
        if (settled && empty()) {
          CheckSaveCompletionProgress();
          auto saves = tally();
          spdlog::info("Terminal save completion: {}", saves);
          pImpl->completionPhase = Impl::CompletionPhase::Completed;
          return {SaveCompletionResult::Phase::WritesCompleted, durable,
                  std::move(saves)};
        }
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
  } catch (const std::exception& e) {
    pImpl->saveStorageFailed = true;
    throw std::runtime_error(fmt::format("{} ({})", e.what(), tally()));
  } catch (...) {
    pImpl->saveStorageFailed = true;
    throw;
  }
}

bool WorldState::SupportsPersistenceFences() const
{
  // An acknowledgement means durable only where the storage says so, and a
  // fence needs the outcome of the exact batch that carried its references.
  return pImpl->saveStorage && pImpl->saveStorage->SupportsDurableUpsert() &&
    pImpl->saveStorage->SupportsUpsertOutcomes();
}

uint32_t WorldState::BeginPersistenceFence(const std::vector<uint32_t>& formIds)
{
  if (!SupportsPersistenceFences()) {
    throw std::runtime_error(
      "Durable persistence fences require a save storage whose acknowledged "
      "saves are durable");
  }
  if (formIds.empty() || formIds.size() > 64 ||
      pImpl->persistenceFences.size() >= 64) {
    throw std::runtime_error("Persistence fence capacity exceeded");
  }
  if (pImpl->formLoadingInProgress) {
    throw std::runtime_error("Persistence fences cannot begin while forms load");
  }
  // The whole group is checked before any save is asked for.
  std::vector<MpObjectReference*> references;
  std::set<uint32_t> unique;
  for (const auto id : formIds) {
    const auto found = forms.find(id);
    auto* reference = found != forms.end() && found->second
      ? found->second->AsObjectReference()
      : nullptr;
    if (!reference || reference->GetIdx() == FormIndex::g_invalidIdx ||
        !unique.insert(id).second) {
      throw std::runtime_error(
        "A persistence fence needs unique references that are in the world");
    }
    references.push_back(reference);
  }
  Impl::PersistenceFence fence;
  fence.targets.reserve(references.size());
  // Each is queued now, after whatever changed it; a batch already in flight
  // carries an older snapshot and does not count, so all of them go in the
  // next batch together.
  for (auto* reference : references) {
    RequestSave(*reference);
    fence.targets.push_back({ reference->GetFormId(),
                              reference->GetChangeForm().formDesc, 0, false });
  }
  do {
    ++pImpl->nextFenceTicket;
  } while (pImpl->nextFenceTicket == 0 ||
           pImpl->persistenceFences.count(pImpl->nextFenceTicket));
  pImpl->persistenceFences.emplace(pImpl->nextFenceTicket, std::move(fence));
  return pImpl->nextFenceTicket;
}

bool WorldState::PollPersistenceFence(uint32_t ticket) const
{
  const auto found = pImpl->persistenceFences.find(ticket);
  if (found == pImpl->persistenceFences.end() || found->second.invalidated) {
    throw std::runtime_error("Unknown or invalidated persistence fence");
  }
  return std::all_of(found->second.targets.begin(),
                     found->second.targets.end(),
                     [](const auto& target) { return target.acknowledged; });
}

void WorldState::CancelPersistenceFence(uint32_t ticket)
{
  pImpl->persistenceFences.erase(ticket);
}

void WorldState::TickSaveStorage(const std::chrono::system_clock::time_point& now)
{
  try {
    TickSaveStorageImpl(now);
  } catch (...) {
    pImpl->saveStorageFailed = true;
    throw;
  }
}

void WorldState::TickSaveStorageImpl(const std::chrono::system_clock::time_point&)
{
  if (pImpl->saveStoragePumping) {
    throw std::runtime_error("Cannot recursively pump save storage");
  }
  // Storage code can call back into the world. Keep its owner alive and reject
  // nested pumps/attachment until every storage call in this pump has returned.
  auto storage = pImpl->saveStorage;
  if (!storage) {
    return;
  }
  Viet::ScopedTask<bool> pumping([](bool& value) { value = false; },
                                pImpl->saveStoragePumping);
  pImpl->saveStoragePumping = true;

  try {
    storage->Tick();
  } catch (const std::exception& e) {
    pImpl->saveStorageFailed = true;
    // This error has no submission identity. Keep any active attempt and do
    // not invent an accepted write from whichever form now owns a descriptor.
    spdlog::error("TickSaveStorage - uncorrelated storage error: {}", e.what());
  }

  CheckSaveCompletionProgress();
  if (pImpl->saveStorageBusy) {
    return;
  }

  if (pImpl->pendingChanges.empty() && pImpl->retryBatch.rows.empty()) {
    return;
  }

  std::shared_ptr<Impl::SaveAttempt> attempt;
  bool published = false;
  try {
    // Retain exact accepted rows independently of the vector storage consumes.
    // Every allocation, including MSVC's map sentinel, precedes publication.
    attempt = std::make_shared<Impl::SaveAttempt>();
    attempt->sequence = ++pImpl->nextSaveSequence;
    attempt->submittedAt = std::chrono::steady_clock::now();
    auto candidate = PendingSaveDetail::Prepare(pImpl->pendingChanges, pImpl->retryBatch);
    attempt->backup.Swap(candidate);
    auto submittedRows = attempt->backup.rows;
    // Metadata belongs to this submitted snapshot, not the actor's later state.
    std::vector<std::pair<Impl::ReceiptKey, Impl::SavedReceipt>> receipts;
    std::vector<std::optional<MpChangeForm>> eligibleTransferRows;
    for (const auto& changeForm : attempt->backup.rows) {
      if (!changeForm) {
        continue;
      }
      const auto& binding = attempt->backup.origins.at(changeForm->formDesc);
      auto origin = binding.lock();
      if (!origin) continue;
      auto live = forms.find(origin->GetFormId());
      auto actor = origin->AsActor();
      if (live == forms.end() || live->second != origin || !actor ||
          actor->GetProfileId() != changeForm->profileId) continue;
      eligibleTransferRows.push_back(changeForm);
      if (changeForm->profileId <= 0) continue;
      auto key = Impl::ReceiptKey{changeForm->formDesc, changeForm->profileId};
      auto cached = pImpl->savedInventoryReceipts.find(key);
      if (cached != pImpl->savedInventoryReceipts.end() &&
          cached->second.form.lock() == origin) {
        auto dump = changeForm->dynamicFields.GetValueDump(
          MpObjectReference::kInventoryReceiptProperty);
        receipts.push_back({key, {dump, binding}});
      }
    }
    std::weak_ptr<MerchantTransferController> controller = pImpl->merchantTransfers;
    auto transfers = pImpl->merchantTransfers->CaptureSubmittedBatch(eligibleTransferRows);
    std::weak_ptr<Impl> weakState = pImpl;
    auto finalizeAction = [weakState, attempt, receipts = std::move(receipts),
                           controller, transfers = std::move(transfers)](std::exception_ptr error) {
      auto state = weakState.lock();
      if (!state || state->activeSave != attempt ||
          attempt->phase == Impl::SaveAttempt::Phase::Retired) return;
      if (error) {
        state->FailSave(attempt);
        try { std::rethrow_exception(error); }
        catch (const std::exception& failure) {
          spdlog::error("TickSaveStorage - asynchronous save failed: {}", failure.what());
        } catch (...) {
          spdlog::error("TickSaveStorage - asynchronous save failed with nonstandard exception");
        }
        return;
      }
      try {
        for (const auto& saved : receipts) {
          auto current = state->savedInventoryReceipts.find(saved.first);
          auto form = saved.second.form.lock();
          auto actor = form ? form->AsActor() : nullptr;
          if (current != state->savedInventoryReceipts.end() && actor &&
              actor->GetProfileId() == saved.first.second && current->second.form.lock() == form) {
            current->second.dump = saved.second.dump;
          }
        }
        if (auto current = controller.lock()) current->AcknowledgeSubmittedBatch(transfers);
      } catch (...) {
        state->FailSave(attempt);
        throw;
      }
      if (state->completionPhase == Impl::CompletionPhase::Completing) {
        state->CountStopWrite(*attempt);
      }
      attempt->phase = Impl::SaveAttempt::Phase::Retired;
      state->SettleFences(attempt->sequence, true);
      state->saveStorageBusy = false;
      state->activeSave.reset();
      attempt->backup.Clear();
    };
    auto finalize = std::make_shared<decltype(finalizeAction)>(std::move(finalizeAction));
    decltype(storage)::element_type::UpsertOutcomeCallback receive =
      [weakState, attempt, finalize](std::exception_ptr error) {
        auto state = weakState.lock();
        if (!state) return;
        if (attempt->outcomeSeen || state->activeSave != attempt ||
            attempt->phase == Impl::SaveAttempt::Phase::Retired) {
          state->saveStorageFailed = true;
          if (state->activeSave == attempt &&
              attempt->phase == Impl::SaveAttempt::Phase::Submitting) attempt->duplicateOutcome = true;
          return;
        }
        attempt->outcomeSeen = true;
        if (attempt->phase == Impl::SaveAttempt::Phase::Submitting) {
          attempt->stagedOutcome = std::move(error);
          return;
        }
        (*finalize)(std::move(error));
      };
    // Inline outcomes stay provisional until the submission call returns.
    pImpl->activeSave = attempt;
    pImpl->MarkFencesSubmitted(*attempt);
    pImpl->saveStorageBusy = true;
    pImpl->pendingChanges.clear();
    pImpl->retryBatch.Clear();
    published = true;
    CheckSaveCompletionProgress();
    storage->UpsertWithOutcome(std::move(submittedRows), receive);
    attempt->phase = Impl::SaveAttempt::Phase::Waiting;
    if (attempt->duplicateOutcome) pImpl->FailSave(attempt);
    else if (attempt->stagedOutcome) (*finalize)(*attempt->stagedOutcome);
  } catch (std::exception& e) {
    pImpl->saveStorageFailed = true;
    if (published) pImpl->FailSave(attempt);
    spdlog::error("TickSaveStorage - Upsert failed with {}", e.what());
    return;
  } catch (...) {
    pImpl->saveStorageFailed = true;
    if (published) pImpl->FailSave(attempt);
    throw;
  }

  // The submission returned successfully. A terminal deadline refusal must
  // not masquerade as a rejected Upsert and retire a still-accepted job.
  CheckSaveCompletionProgress();
  // Recycling can also call back into the world. Never pass its live pending
  // queue to storage or replace work queued by either callback boundary.
  std::vector<std::optional<MpChangeForm>> recycled;
  storage->GetRecycledChangeFormsBuffer(recycled);
}

void WorldState::TickTimers(const std::chrono::system_clock::time_point&)
{
  timerEffects.TickTimers();
  timerRegular.TickTimers();

  for (auto& entry : pImpl->relootTimeForTypes) {
    entry.timer.TickTimers();
  }
}

void WorldState::SendPapyrusEvent(MpForm* form, const char* eventName,
                                  const VarValue* arguments,
                                  size_t argumentsCount, MpActor* eventActor)
{
  std::vector<VarValue> args = { arguments, arguments + argumentsCount };

  if (spdlog::should_log(spdlog::level::trace)) {
    std::vector<std::string> argsStrings(args.size());
    for (size_t i = 0; i < args.size(); ++i) {
      argsStrings[i] = args[i].ToString();
    }

    if (!strcmp(eventName, "OnTrigger")) {
      static std::once_flag g_once;
      std::call_once(g_once, [&] {
        spdlog::trace("WorldState::SendPapyrusEvent {:x} - {} [{}]",
                      form->GetFormId(), eventName,
                      fmt::join(argsStrings, ", "));
        spdlog::trace("WorldState::SendPapyrusEvent {:x} - Muting {} globally "
                      "to keep logs clear",
                      form->GetFormId(), eventName);
      });
    } else {
      spdlog::trace("WorldState::SendPapyrusEvent {:x} - {} [{}]",
                    form->GetFormId(), eventName,
                    fmt::join(argsStrings, ", "));
    }
  }

  VirtualMachine::OnEnter onEnter = [&](const StackData& stackData) {
    pImpl->policy->BeforeSendPapyrusEvent(
      form, eventName, arguments, argumentsCount,
      stackData.stackIdHolder.GetStackId(), eventActor);
  };
  auto& vm = GetPapyrusVm();
  vm.SendEvent(form->ToGameObject(), eventName, args, onEnter);
  // THORNSWOOD (Thornswood #8402). What the event changed in the
  // reference's scripts is saved with it.
  if (auto refr = form->AsObjectReference()) {
    refr->SaveScriptsIfChanged();
  }

  // THORNSWOOD (Thornswood #8191). In the game a reference's events reach
  // the scripts of every quest alias that holds it, and an actor's the
  // scripts of the magic effects on it, as well as its own. OnInit and
  // OnUpdate are each script object's own and are not passed on.
  if (!Utils::stricmp(eventName, "OnInit") ||
      !Utils::stricmp(eventName, "OnUpdate")) {
    return;
  }
  if (pImpl->quests) {
    for (auto& alias : pImpl->quests->AliasesHolding(form->GetFormId())) {
      SendScriptObjectEvent(alias, eventName, args, form, eventActor);
    }
  }
  if (pImpl->magicEffectScripts) {
    for (auto& effect :
         pImpl->magicEffectScripts->EffectsOn(form->GetFormId())) {
      SendScriptObjectEvent(effect, eventName, args, form, eventActor);
    }
  }
}

void WorldState::SendScriptObjectEvent(
  const std::shared_ptr<IGameObject>& object, const char* eventName,
  const std::vector<VarValue>& arguments, MpForm* form, MpActor* eventActor)
{
  const auto effect =
    std::dynamic_pointer_cast<ActiveMagicEffectGameObject>(object);
  VirtualMachine::OnEnter onEnter = [&](const StackData& stackData) {
    const auto stackId = stackData.stackIdHolder.GetStackId();
    pImpl->policy->BeforeSendPapyrusEvent(form, eventName, arguments.data(),
                                          arguments.size(), stackId,
                                          eventActor);
    // Thornswood #9889: what the effect's script places is that effect's.
    if (effect) {
      pImpl->policy->SetRunningEffect(stackId, effect);
    }
  };
  GetPapyrusVm().SendEvent(object, eventName, arguments, onEnter);
  // THORNSWOOD (Thornswood #8402). What the event changed in a quest's or
  // an alias's scripts is saved with the quest.
  if (pImpl->quests) {
    pImpl->quests->SaveScriptsIfChanged(object.get());
  }
}

VarValue WorldState::CallScriptObjectMethod(IGameObject* object,
                                            const char* methodName,
                                            std::vector<VarValue>& arguments,
                                            MpActor* actor)
{
  auto& vm = GetPapyrusVm();
  std::shared_ptr<StackData> stackData(new StackData{ StackIdHolder{ vm } });
  pImpl->policy->SetDefaultActor(stackData->stackIdHolder.GetStackId(),
                                 actor);
  pImpl->policy->SetRunningEffect(stackData->stackIdHolder.GetStackId(), {});
  auto res = vm.CallMethod(object, methodName, arguments, stackData);
  // THORNSWOOD (Thornswood #8402). What the call changed is saved, as after
  // an event.
  if (auto refr = GetFormPtr<MpObjectReference>(VarValue(object))) {
    refr->SaveScriptsIfChanged();
  }
  if (pImpl->quests) {
    pImpl->quests->SaveScriptsIfChanged(object);
  }
  return res;
}

Quests& WorldState::GetQuests()
{
  if (!pImpl->quests) {
    pImpl->quests = std::make_unique<Quests>(*this);
  }
  return *pImpl->quests;
}

void WorldState::SetItemHolder(uint32_t itemRefId, uint32_t holderId)
{
  pImpl->itemHolders[itemRefId] = holderId;
}

std::optional<uint32_t> WorldState::GetItemHolder(uint32_t itemRefId) const
{
  auto it = pImpl->itemHolders.find(itemRefId);
  if (it == pImpl->itemHolders.end()) {
    return std::nullopt;
  }
  return it->second;
}

void WorldState::ForgetItemHolder(uint32_t itemRefId)
{
  pImpl->itemHolders.erase(itemRefId);
}

void WorldState::LetGoOfReusedItemIds()
{
  if (!HasEspm()) {
    return;
  }
  const auto isTheItem = [&](uint32_t id, uint32_t baseId) {
    const auto it = forms.find(id);
    const auto ref =
      it == forms.end() ? nullptr : it->second->AsObjectReference();
    return ref && !ref->AsActor() && ref->GetBaseId() == baseId;
  };
  const auto heldNow = pImpl->itemHolders;
  for (const auto& [itemRefId, holderId] : heldNow) {
    const auto holder = holderId
      ? std::dynamic_pointer_cast<MpObjectReference>(LookupFormById(holderId))
      : nullptr;
    if (!holder) {
      continue;
    }
    const auto& entries = holder->GetInventory().entries;
    const auto entry = std::find_if(
      entries.begin(), entries.end(),
      [&](const auto& held) { return held.reference == itemRefId; });
    if (entry == entries.end() || isTheItem(itemRefId, entry->baseId)) {
      continue;
    }
    ForgetItemHolder(itemRefId);
    holder->LetGoOfItemReference(itemRefId);
    spdlog::warn("{:x} holds an ordinary item in place of its own {:x}, which "
                 "a restart had let go of",
                 holderId, itemRefId);
  }
  GetQuests().LetGoOfReusedItemIds();
}

MagicEffectScripts& WorldState::GetMagicEffectScripts()
{
  if (!pImpl->magicEffectScripts) {
    pImpl->magicEffectScripts = std::make_unique<MagicEffectScripts>(*this);
  }
  return *pImpl->magicEffectScripts;
}

GlobalVariables& WorldState::GetGlobalVariables()
{
  if (!pImpl->globalVariables) {
    pImpl->globalVariables = std::make_unique<GlobalVariables>(*this);
  }
  return *pImpl->globalVariables;
}

uint32_t WorldState::CountDeadActorsOfBase(uint32_t baseId)
{
  uint32_t dead = 0;
  for (auto& [formId, form] : forms) {
    auto actor = dynamic_cast<MpActor*>(form.get());
    if (actor && actor->GetBaseId() == baseId && actor->IsDead()) {
      ++dead;
    }
  }
  if (!espm) {
    return dead;
  }

  auto& br = espm->GetBrowser();
  if (!pImpl->placedActorsByBase) {
    pImpl->placedActorsByBase.emplace();
    for (const auto& lookup : br.GetDistinctRecordsByType("REFR")) {
      auto achr = espm::Convert<espm::ACHR>(lookup.rec);
      if (!achr) {
        continue;
      }
      const auto base = lookup.ToGlobalId(achr->GetData(GetEspmCache()).baseId);
      (*pImpl->placedActorsByBase)[base].push_back(
        lookup.ToGlobalId(achr->GetId()));
    }
  }

  // A placed actor that is not loaded is as its saved state says, and with
  // none, as its record says.
  auto it = pImpl->placedActorsByBase->find(baseId);
  if (it == pImpl->placedActorsByBase->end()) {
    return dead;
  }
  for (auto refId : it->second) {
    if (forms.count(refId)) {
      continue;
    }
    auto saved = pImpl->changeFormsForDeferredLoad.find(refId);
    if (saved != pImpl->changeFormsForDeferredLoad.end()) {
      dead += saved->second.isDead ? 1 : 0;
      continue;
    }
    auto achr = espm::Convert<espm::ACHR>(br.LookupById(refId).rec);
    if (achr && achr->StartsDead()) {
      ++dead;
    }
  }
  return dead;
}

MpActor* WorldState::FindDefaultActor(int32_t stackId) const
{
  return pImpl->policy->FindDefaultActor(stackId);
}

const std::set<MpObjectReference*>& WorldState::GetNeighborsByPosition(
  uint32_t cellOrWorld, int16_t cellX, int16_t cellY)
{
  if (espm && !pImpl->chunkLoadingInProgress) {
    Viet::ScopedTask<bool> task([](bool& st) { st = false; },
                                pImpl->chunkLoadingInProgress);
    pImpl->chunkLoadingInProgress = true;

    auto& br = espm->GetBrowser();
    for (int16_t x = cellX - 1; x <= cellX + 1; ++x) {
      for (int16_t y = cellY - 1; y <= cellY + 1; ++y) {
        const bool loaded = grids[cellOrWorld].loadedChunks[x][y];
        if (!loaded) {
          for (size_t i = 0; i < espmFiles.size(); ++i) {
            auto combMapping = br.GetCombMapping(i);
            auto rawMapping = br.GetRawMapping(i);
            uint32_t mappedCellOrWorld =
              espm::utils::GetMappedId(cellOrWorld, *rawMapping);
            auto records = br.GetRecordsAtPos(mappedCellOrWorld, x, y);
            for (auto rec : *records[i]) {
              auto mappedId =
                espm::utils::GetMappedId(rec->GetId(), *combMapping);
              assert(mappedId < 0xff000000);
              LoadForm(mappedId);
            }
          }
          // Do not keep "loaded" reference here since LoadForm would
          // invalidate this reference
          grids[cellOrWorld].loadedChunks[x][y] = true;
        }
      }
    }
  }

  auto& neighbours =
    grids[cellOrWorld].grid->GetNeighboursByPosition(cellX, cellY);
  return neighbours;
}

const std::set<MpObjectReference*>& WorldState::GetLoadedNeighborsByPosition(
  uint32_t cellOrWorld, int16_t cellX, int16_t cellY)
{
  auto state = std::make_pair(&pImpl->chunkLoadingInProgress, pImpl->chunkLoadingInProgress);
  Viet::ScopedTask<decltype(state)> restore(
    [](decltype(state)& value) { *value.first = value.second; }, state);
  pImpl->chunkLoadingInProgress = true;
  return GetNeighborsByPosition(cellOrWorld, cellX, cellY);
}

WorldState::ChunkDiscoveryDeferral::ChunkDiscoveryDeferral(
  WorldState& worldState)
  : inProgress(worldState.pImpl->chunkLoadingInProgress)
  , previous(worldState.pImpl->chunkLoadingInProgress)
{
  inProgress = true;
}

WorldState::ChunkDiscoveryDeferral::~ChunkDiscoveryDeferral()
{
  inProgress = previous;
}

size_t WorldState::PrepareNpcLoad()
{
  if (!pImpl->placedActorIds) {
    std::vector<uint32_t> ids;
    for (const auto& lookup :
         GetEspm().GetBrowser().GetDistinctRecordsByType("REFR")) {
      if (lookup.rec->GetType() == "ACHR") {
        ids.push_back(lookup.ToGlobalId(lookup.rec->GetId()));
      }
    }
    std::sort(ids.begin(), ids.end());
    pImpl->placedActorIds = std::move(ids);
  }
  return pImpl->placedActorIds->size();
}

void WorldState::SetNpcPlacementExclusions(const std::vector<uint32_t>& ids)
{
  if (ids.size() > 20000) throw std::invalid_argument("Too many NPC exclusions");
  std::unordered_set<uint32_t> next;
  for (const auto id : ids) {
    if (id >= 0xff000000 ||
        FormDesc::FromFormId(id, espmFiles) == FormDesc{0x14, "Skyrim.esm"}) {
      throw std::invalid_argument("Exclusions require existing placed NPC identities");
    }
    const auto lookup = GetEspm().GetBrowser().LookupById(id);
    if (!lookup.rec || lookup.rec->GetType() != "ACHR") {
      throw std::invalid_argument("An NPC exclusion must name an ACHR record");
    }
    if (pImpl->serverMadeNpcPlacements.count(id)) {
      throw std::invalid_argument(
        "A placement cannot be both excluded and server-made");
    }
    const auto loaded = LookupFormByIdNoLoad(id);
    const auto deferred = pImpl->changeFormsForDeferredLoad.find(id);
    if (deferred != pImpl->changeFormsForDeferredLoad.end() &&
        deferred->second.profileId >= 0) {
      throw std::invalid_argument("An NPC exclusion cannot affect a saved human identity");
    }
    if (loaded) {
      const auto actor = loaded->AsActor();
      if (!actor || actor->IsCreatedAsPlayer() || actor->GetProfileId() >= 0 ||
          actor->GetUserId() != Networking::InvalidUserId) {
        throw std::invalid_argument("An NPC exclusion cannot affect a human identity");
      }
    }
    next.insert(id);
  }
  // Validate the whole policy before changing any reference. Saved identities
  // already in the world are hidden and stopped; future loads never create them.
  pImpl->npcPlacementExclusions = std::move(next);
  for (const auto id : pImpl->npcPlacementExclusions) {
    const auto loaded = LookupFormByIdNoLoad(id);
    if (loaded && loaded->AsActor()) {
      auto& actor = *loaded->AsActor();
      actor.SetServerControlled(true);
      actor.StopServerMovement();
      actor.Disable();
    }
  }
}

void WorldState::SetServerMadeNpcPlacements(const std::vector<uint32_t>& ids)
{
  if (ids.size() > 20000) {
    throw std::invalid_argument("Too many server-made NPC placements");
  }
  std::unordered_set<uint32_t> next;
  for (const auto id : ids) {
    if (id >= 0xff000000 ||
        FormDesc::FromFormId(id, espmFiles) == FormDesc{ 0x14, "Skyrim.esm" }) {
      throw std::invalid_argument(
        "Server-made placements require existing placed NPC identities");
    }
    const auto lookup = GetEspm().GetBrowser().LookupById(id);
    if (!lookup.rec || lookup.rec->GetType() != "ACHR") {
      throw std::invalid_argument(
        "A server-made placement must name an ACHR record");
    }
    if (pImpl->npcPlacementExclusions.count(id)) {
      throw std::invalid_argument(
        "A placement cannot be both excluded and server-made");
    }
    next.insert(id);
  }
  // Validate the whole list before changing the policy. A placement already
  // made keeps its form; one its plugin switches off is made by the next
  // load that reaches it (LoadNpcBatch or a chunk).
  pImpl->serverMadeNpcPlacements = std::move(next);
}

std::vector<uint32_t> WorldState::GetLoadedNpcIds() const
{
  std::vector<uint32_t> ids;
  for (const auto& [id, form] : forms) {
    const auto actor = form->AsActor();
    if (actor && !actor->IsCreatedAsPlayer() && actor->GetProfileId() < 0 &&
        actor->GetUserId() == Networking::InvalidUserId) ids.push_back(id);
  }
  std::sort(ids.begin(), ids.end());
  return ids;
}

WorldState::NpcLoadBatch WorldState::LoadNpcBatch(size_t cursor, size_t limit)
{
  if (limit == 0 || limit > 128) {
    throw std::invalid_argument("NPC batch limit must be from 1 to 128");
  }
  PrepareNpcLoad();

  const auto& ids = *pImpl->placedActorIds;
  if (cursor > ids.size()) {
    throw std::out_of_range("NPC batch cursor exceeds the placed cast");
  }
  const auto end = cursor + std::min(limit, ids.size() - cursor);
  NpcLoadBatch result{ end, ids.size(), {} };

  // ForceSubscriptionsUpdate normally discovers nine surrounding chunks.
  // Keep subscriptions to already loaded references, but defer discovery so
  // one preload request cannot turn into an unbounded world load.
  auto chunkState = std::make_pair(&pImpl->chunkLoadingInProgress,
                                   pImpl->chunkLoadingInProgress);
  Viet::ScopedTask<decltype(chunkState)> restore(
    [](decltype(chunkState)& state) { *state.first = state.second; },
    chunkState);
  pImpl->chunkLoadingInProgress = true;
  for (size_t i = cursor; i < end; ++i) {
    if (pImpl->npcPlacementExclusions.count(ids[i])) continue;
    // The vanilla human reference is an ACHR record too. It is not an NPC
    // and must not be instantiated as a second character by the preloader.
    const auto desc = FormDesc::FromFormId(ids[i], espmFiles);
    if (desc == FormDesc{ 0x14, "Skyrim.esm" }) {
      continue;
    }
    const auto& form = LookupFormById(ids[i]);
    if (form && form->AsActor()) {
      result.actorIds.push_back(ids[i]);
    }
  }
  return result;
}

namespace {
// GetAllForms' modIndex is a form id's top byte: a full plugin's index, 0x00
// to 0xFD, or 0xFF for the forms the server made. Thornswood #1715: a light
// plugin has no top byte of its own, every light form has 0xFE there, so a
// light plugin is 0x100 + its light index, the index SKSE's Game.GetModName
// takes for it (CallNativeApi.cpp, kLightModOffset).
constexpr uint32_t kLightModOffset = 0x100;

uint32_t AllFormsModIndexOf(uint32_t formId)
{
  const auto topByte = formId >> 24;
  if (topByte == espm::PluginSlot::kLightTopByte) {
    return kLightModOffset + ((formId >> 12) & 0xFFF);
  }
  return topByte;
}
}

void WorldState::ForgetAllFormsOf(uint32_t formId)
{
  pImpl->allFormsByModIndexCache.erase(AllFormsModIndexOf(formId));
}

std::shared_ptr<std::vector<uint32_t>> WorldState::GetAllForms(
  uint32_t modIndex)
{
  const bool light = modIndex >= kLightModOffset &&
    modIndex < kLightModOffset + espm::PluginSlot::kMaxLightPlugins;
  if (!light &&
      (modIndex > 0xFF || modIndex == espm::PluginSlot::kLightTopByte)) {
    spdlog::error("WorldState::GetAllForms - Invalid mod index {}", modIndex);
    return nullptr;
  }
  const auto inMod = [&](uint32_t formId) {
    return AllFormsModIndexOf(formId) == modIndex;
  };

  // The answer is kept until a form of this plugin is added or removed
  // (ForgetAllFormsOf). A caller keeps the list it was given: a later change
  // makes a new list and never edits one handed out.
  auto& resCache = pImpl->allFormsByModIndexCache[modIndex];

  if (!resCache) {
    // Deduplicate form IDs
    // TODO: Consider cleaning changeFormsForDeferredLoad after adding a form
    // so we don't need de-duplicate in runtime
    std::unordered_set<uint32_t> formIds;
    for (const auto& p : forms) {
      if (inMod(p.first)) {
        formIds.insert(p.first);
      }
    }
    for (const auto& p : pImpl->changeFormsForDeferredLoad) {
      if (inMod(p.first)) {
        formIds.insert(p.first);
      }
    }

    for (auto failedToAttachFormId : pImpl->attachEspmRecordFailures) {
      formIds.erase(failedToAttachFormId);
    }

    resCache =
      std::make_shared<std::vector<uint32_t>>(formIds.begin(), formIds.end());
  }

  return resCache;
}

void WorldState::ForgetRefrByIdx(MpObjectReference* refr)
{
  const auto idx = refr->GetIdx();
  if (idx < refrByIdxUnreliable.size() && refrByIdxUnreliable[idx] == refr) {
    refrByIdxUnreliable[idx] = nullptr;
  }
}
MpForm* WorldState::LookupFormByIdx(int idx)
{
  if (formIdxManager) {
    if (idx >= 0 && idx < refrByIdxUnreliable.size()) {
      auto refr = refrByIdxUnreliable[idx];
      if (refr && refr->GetIdx() == idx) {
        return refr;
      }
    }
  }
  return nullptr;
}

espm::Loader& WorldState::GetEspm() const
{
  if (!espm) {
    throw std::runtime_error("No espm attached");
  }
  return *espm;
}

bool WorldState::FirstAskForMissingScript(const std::string& scriptName)
{
  return pImpl->missingScriptsSaid
    .insert(CIString{ scriptName.begin(), scriptName.end() })
    .second;
}

bool WorldState::HasEspm() const
{
  return !!espm;
}

bool WorldState::IsLoadedRace(uint32_t raceId) const
{
  return espm && espm::Convert<espm::RACE>(
    espm->GetBrowser().LookupById(raceId).rec) != nullptr;
}

espm::CompressedFieldsCache& WorldState::GetEspmCache()
{
  if (!espmCache) {
    throw std::runtime_error("No espm cache found");
  }
  return *espmCache;
}

std::optional<float> WorldState::LowestGround(uint32_t cellOrWorld,
                                              const NiPoint3& pos)
{
  if (!espm) {
    return std::nullopt;
  }
  return pImpl->ground.Lowest(espm->GetBrowser(), cellOrWorld, pos);
}

std::optional<float> WorldState::WaterDepth(uint32_t cellOrWorld,
                                            const NiPoint3& pos)
{
  return pImpl->water.Depth(*this, cellOrWorld, pos);
}

void WorldState::ReadWorldGround()
{
  if (espm) {
    pImpl->ground.Read(espm->GetBrowser());
    pImpl->water.Read(espm->GetBrowser());
  }
}

IScriptStorage* WorldState::GetScriptStorage() const
{
  return pImpl->scriptStorage.get();
}

struct LazyState
{
  std::shared_ptr<PexScript> pex;
  std::vector<uint8_t> pexBin;

  // With Papyrus hotreload enabled, this variable hold references to
  // previous versions of pex files. This prevents the invalidation of
  // string/identifier types of VarValue
  std::vector<std::shared_ptr<PexScript>> oldPexHolder;
};

PexScript::Lazy CreatePexScriptLazy(
  const CIString& required, std::shared_ptr<IScriptStorage> scriptStorage,
  std::shared_ptr<spdlog::logger> logger, bool enableHotReload)
{
  auto lazyState = std::make_shared<LazyState>();

  PexScript::Lazy lazy;
  lazy.source = required.data();
  lazy.fn = [lazyState, scriptStorage, required, logger, enableHotReload]() {
    if (enableHotReload) {
      auto requiredPex = scriptStorage->GetScriptPex(required.data());
      if (requiredPex != lazyState->pexBin) {
        lazyState->oldPexHolder.push_back(lazyState->pex);
        lazyState->pex.reset();
        lazyState->pexBin = requiredPex;
        logger->info("Papyrus script {} has been reloaded", required);
      }
    }

    if (!lazyState->pex) {
      auto requiredPex = scriptStorage->GetScriptPex(required.data());
      if (requiredPex.empty()) {
        throw std::runtime_error(
          "'" + std::string({ required.begin(), required.end() }) +
          "' is listed but failed to "
          "load from the storage");
      }
      auto pexStructure = Reader({ requiredPex }).GetSourceStructures();
      lazyState->pex = pexStructure[0];
    }
    return lazyState->pex;
  };

  return lazy;
}

VirtualMachine& WorldState::GetPapyrusVm()
{
  if (!pImpl->vm) {
    std::vector<PexScript::Lazy> pexStructures;
    std::vector<std::string> scriptNames;

    auto scriptStorage = pImpl->scriptStorage;
    if (!scriptStorage) {
      logger->error("Required scriptStorage to be non-null");
      pImpl->vm.reset(
        new VirtualMachine(std::vector<std::shared_ptr<PexScript>>()));
      return *pImpl->vm;
    }

    auto& scripts = scriptStorage->ListScripts(false);
    for (auto& required : scripts) {
      auto lazy = CreatePexScriptLazy(required, scriptStorage, this->logger,
                                      this->isPapyrusHotReloadEnabled);
      pexStructures.push_back(lazy);
    }

    if (!pexStructures.empty()) {
      pImpl->vm.reset(new VirtualMachine(pexStructures));

      pImpl->vm->SetMissingScriptHandler(
        [scriptStorage, this](std::string className) {
          std::optional<PexScript::Lazy> result;

          CIString classNameCi = { className.begin(), className.end() };
          if (scriptStorage->ListScripts(true).count(classNameCi)) {
            result =
              CreatePexScriptLazy(classNameCi, scriptStorage, this->logger,
                                  this->isPapyrusHotReloadEnabled);
          }
          return result;
        });

      pImpl->classes =
        PapyrusClassesFactory::CreateAndRegister(*pImpl->vm, pImpl->policy);
    }
  }

  return *pImpl->vm;
}

const std::set<uint32_t>& WorldState::GetActorsByProfileId(
  int32_t profileId) const
{
  static const std::set<uint32_t> kEmptySet;

  auto it = actorIdByProfileId.find(profileId);
  if (it == actorIdByProfileId.end()) {
    return kEmptySet;
  }
  return it->second;
}

const std::set<uint32_t>& WorldState::GetActorsByPrivateIndexedProperty(
  const std::string& privateIndexedPropertyMapKey) const
{
  static const std::set<uint32_t> kEmptySet;

  auto it = actorIdByPrivateIndexedProperty.find(privateIndexedPropertyMapKey);
  if (it == actorIdByPrivateIndexedProperty.end()) {
    return kEmptySet;
  }
  return it->second;
}

std::vector<uint32_t> WorldState::FindCellDesignObjects(const std::string& uuidJson)
{
  static constexpr auto key = "private.indexed.cellDesignObjectUuid";
  static constexpr auto retired = "private.cellDesignRetiredUuid";
  const auto uuid = nlohmann::json::parse(uuidJson, nullptr, false);
  if (!uuid.is_string() || uuid.get_ref<const std::string&>().empty()) return {};
  const auto& indexed = GetActorsByPrivateIndexedProperty(
    MakePrivateIndexedPropertyMapKey(key, uuidJson));
  std::vector<uint32_t> result;
  for (const auto id : indexed) {
    const auto& form = LookupFormByIdNoLoad(id);
    const auto* ref = form ? form->AsObjectReference() : nullptr;
    if (!ref || ref->AsActor() || ref->IsDeleted() || ref->IsEspmForm()) continue;
    const auto& fields = ref->GetDynamicFields();
    if (fields.GetValueDump(key) != uuidJson || fields.GetValueDump(retired) == uuidJson) continue;
    result.push_back(id);
  }
  return result;
}

std::string WorldState::MakePrivateIndexedPropertyMapKey(
  const std::string& propertyName, const std::string& propertyValueStringified)
{
  return propertyName + '=' + propertyValueStringified;
}

uint32_t WorldState::GenerateFormId()
{
  // An id whose saved record could not be read is still that record's: a new
  // form under it would be saved over the file (Thornswood #1269).
  while (LookupFormById(pImpl->nextId) ||
         pImpl->unreadableChangeForms.count(pImpl->nextId)) {
    ++pImpl->nextId;
  }
  return pImpl->nextId++;
}

void WorldState::KeepUnreadableChangeForm(uint32_t formId, int32_t profileId)
{
  // Only the server's own forms are handed out by GenerateFormId. A placed
  // reference from a plugin keeps its id whatever happens to its save.
  if (formId < 0xff000000) {
    return;
  }
  pImpl->unreadableChangeForms[formId] = profileId;
  spdlog::warn("ChangeForm {:x} (profile {}) is kept as it is on disk, and "
               "its id is not given to any new form",
               formId, profileId);
}

const std::map<uint32_t, int32_t>& WorldState::GetUnreadableChangeForms()
  const
{
  return pImpl->unreadableChangeForms;
}

std::vector<uint32_t> WorldState::GetUnreadableChangeFormsOfProfile(
  int32_t profileId) const
{
  std::vector<uint32_t> res;
  for (auto& [formId, ownerProfileId] : pImpl->unreadableChangeForms) {
    if (ownerProfileId == profileId) {
      res.push_back(formId);
    }
  }
  return res;
}

void WorldState::SetRelootTime(const std::string& recordType,
                               std::chrono::system_clock::duration time)
{
  auto it = std::find_if(pImpl->relootTimeForTypes.begin(),
                         pImpl->relootTimeForTypes.end(),
                         [&recordType](const RelootTimeForTypesEntry& entry) {
                           return entry.recordType == recordType;
                         });

  if (it != pImpl->relootTimeForTypes.end()) {
    it->time = time;
  } else {
    RelootTimeForTypesEntry entry{ recordType, time };
    entry.timer.SetClock(pImpl->timerClock);
    pImpl->relootTimeForTypes.push_back(std::move(entry));
  }
}

std::chrono::system_clock::time_point WorldState::GetTimerNow() const
{
  return pImpl->timerClock ? pImpl->timerClock()
                           : std::chrono::system_clock::now();
}

void WorldState::SetTimerClock(Viet::Timer::Clock clock)
{
  pImpl->timerClock = clock;
  timerEffects.SetClock(clock);
  timerRegular.SetClock(clock);
  for (auto& entry : pImpl->relootTimeForTypes) {
    entry.timer.SetClock(clock);
  }
}

std::optional<std::chrono::system_clock::duration> WorldState::GetRelootTime(
  const std::string& recordType) const
{
  auto it = std::find_if(pImpl->relootTimeForTypes.begin(),
                         pImpl->relootTimeForTypes.end(),
                         [&recordType](const RelootTimeForTypesEntry& entry) {
                           return entry.recordType == recordType;
                         });

  if (it == pImpl->relootTimeForTypes.end()) {
    return std::nullopt;
  }
  return it->time;
}

bool WorldState::HasKeyword(uint32_t baseId, const char* keyword)
{
  auto lookupRes = GetEspm().GetBrowser().LookupById(baseId);

  if (!lookupRes.rec) {
    return false;
  }

  const auto keywordIds = lookupRes.GetGlobalKeywordIds(GetEspmCache());

  for (auto keywordId : keywordIds) {
    auto rec = GetEspm().GetBrowser().LookupById(keywordId).rec;
    if (rec && !Utils::stricmp(rec->GetEditorId(GetEspmCache()), keyword)) {
      return true;
    }
  }

  return false;
}

bool WorldState::NpcSourceFilesOverriden() const noexcept
{
  return !npcSettings.empty() || defaultSetting.overriden;
}

bool WorldState::IsNpcAllowed(uint32_t refrId) const noexcept
{
  if (npcSettings.empty() && defaultSetting.overriden) {
    return true;
  }
  const auto npcFileIdx = GetFileIdx(refrId);
  for (const auto& [fileName, _] : npcSettings) {
    const auto idx = espmFiles.FindByFileName(fileName);
    if (!idx) {
      return false;
    }
    if (npcFileIdx == idx) {
      return true;
    }
  }
  return false;
}

std::optional<size_t> WorldState::GetFileIdx(uint32_t formId) const noexcept
{
  // Thornswood #1715. Was formId >> 24, which is a place in the load order
  // only for full plugins; every light plugin's form has 0xFE there.
  return espmFiles.FindByFormId(formId);
}

void WorldState::SetNpcSettings(
  std::unordered_map<std::string, NpcSettingsEntry>&& settings)
{
  npcSettings = settings;
}

bool WorldState::RemoveTimer(uint32_t timerId)
{
  return timerRegular.RemoveTimer(timerId);
}

bool WorldState::RemoveEffectTimer(uint32_t timerId)
{
  return timerEffects.RemoveTimer(timerId);
}

void WorldState::SetForbiddenRelootTypes(const std::set<std::string>& types)
{
  pImpl->forbiddenRelootTypes = types;
}

void WorldState::SetForbiddenBaseContainerTypes(
  const std::set<std::string>& types)
{
  pImpl->forbiddenBaseContainerTypes = types;
}

void WorldState::SetEnableConsoleCommandsForAllSetting(bool enable)
{
  enableConsoleCommandsForAll = enable;
}

bool WorldState::IsRelootForbidden(std::string type) const noexcept
{
  return pImpl->forbiddenRelootTypes.find(type) !=
    pImpl->forbiddenRelootTypes.end();
}

bool WorldState::IsBaseContainerForbidden(
  const std::string& type) const noexcept
{
  return pImpl->forbiddenBaseContainerTypes.count(type) > 0;
}

bool WorldState::HasEspmFile(std::string_view filename) const noexcept
{
  return std::find(espmFiles.begin(), espmFiles.end(), filename) !=
    espmFiles.end();
}
