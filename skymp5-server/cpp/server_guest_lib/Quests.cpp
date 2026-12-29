#include "Quests.h"

#include "FormCallbacks.h"
#include "MpActor.h"
#include "MpChangeForms.h"
#include "QuestAliasFills.h"
#include "ScriptVariablesHolder.h"
#include "WorldState.h"
#include "LeveledListUtils.h"
#include "libespm/ACHR.h"
#include "libespm/LVLI.h"
#include "libespm/NPC_.h"
#include "libespm/Utils.h"
#include "libespm/Convert.h"
#include "papyrus-vm/Utils.h"
#include <algorithm>
#include <cmath>
#include <fmt/format.h>
#include <fmt/ranges.h>
#include <spdlog/spdlog.h>

namespace {
// The player's own reference in Skyrim.esm. An alias forced to it is the
// single player's, and on the server nobody is that one person.
constexpr uint32_t kQuestsPlayerRefId = 0x14;

// Why an alias filled from the event that starts its quest is empty
// (Thornswood #8375).
constexpr const char* kQuestsFromEventReason =
  "is filled from the story manager event that starts the quest; a quest "
  "started any other way leaves it empty, as in the game, and the server "
  "sends no story manager events";
}

std::string FindMissingScript(VirtualMachine& vm, const std::string& name)
{
  std::string current = name;
  while (!current.empty()) {
    auto pex = vm.GetPexByName(current);
    if (!pex.fn) {
      return current;
    }
    current = pex.fn()->objectTable[0].parentClassName;
  }
  return "";
}

AliasGameObject::AliasGameObject(QuestGameObject* quest_,
                                 const espm::QUST::Alias& alias)
  : quest(quest_)
  , record(alias)
  , id(static_cast<int32_t>(alias.isLocationAlias ? alias.locationID
                                                  : alias.aliasID))
  , name(alias.aliasName ? alias.aliasName : "")
  , isLocationAlias(alias.isLocationAlias)
{
  stringId = fmt::format("alias {} ({}) of {}", name, id,
                         quest ? quest->GetStringID() : "no quest");
}

const char* AliasGameObject::GetParentNativeScript()
{
  return isLocationAlias ? "LocationAlias" : "ReferenceAlias";
}

bool AliasGameObject::EqualsByValue(const IGameObject& obj) const
{
  return &obj == this;
}

const char* AliasGameObject::GetStringID()
{
  return stringId.data();
}

bool AliasGameObject::IsOptional() const noexcept
{
  return HasFlag(espm::QUST::Alias::Optional);
}

bool AliasGameObject::HasFlag(uint32_t flag) const noexcept
{
  return (record.flags & flag) != 0;
}

void AliasGameObject::SetFilled(uint32_t formId)
{
  const auto oldId = filledId;
  filledId = formId;
  if (quest) {
    quest->GetQuests().OnFilled(this, oldId, formId);
  }
}

void AliasGameObject::ForceTo(uint32_t formId)
{
  SetFilled(formId);
  if (quest) {
    quest->Save();
  }
}

void AliasGameObject::Clear()
{
  ForceTo(0);
}

const std::vector<std::shared_ptr<ActivePexInstance>>&
AliasGameObject::ListActivePexInstances() const
{
  return scripts;
}

void AliasGameObject::AddScript(
  std::shared_ptr<ActivePexInstance> script) noexcept
{
  scripts.push_back(script);
}

QuestGameObject::QuestGameObject(Quests& quests_,
                                 const espm::LookupResult& record_)
  : EspmGameObject(record_)
  , quests(quests_)
  , formId(record_.ToGlobalId(record_.rec->GetId()))
{
  auto& cache = quests.GetWorldState().GetEspmCache();
  auto quest = espm::Convert<espm::QUST>(record.rec);
  const char* edid = record.rec->GetEditorId(cache);
  editorId = edid ? edid : "";
  data = quest->GetData(cache);
  stages = data.questStages;
  fragments = quest->GetFragments(cache);
  for (auto& alias : data.aliases) {
    aliases.push_back(std::make_shared<AliasGameObject>(this, alias));
  }
}

const char* QuestGameObject::GetStringID()
{
  if (stringId.empty()) {
    stringId = fmt::format("quest {} ({:x})", editorId, formId);
  }
  return stringId.data();
}

bool QuestGameObject::IsStageDone(int32_t stage) const
{
  return stagesDone.count(stage) > 0;
}

bool QuestGameObject::IsStartGameEnabled() const noexcept
{
  return data.questData &&
    (data.questData->mainFlags &
     espm::QUST::QuestData::MainFlags::StartGameEnabled);
}

std::shared_ptr<AliasGameObject> QuestGameObject::GetAlias(
  int32_t aliasId) const
{
  for (auto& alias : aliases) {
    if (alias->GetId() == aliasId) {
      return alias;
    }
  }
  return nullptr;
}

// THORNSWOOD (Thornswood #8375). An alias is filled the way its record
// says, as the game fills it. The fill kinds, from xEdit's QUST definition
// and measured on Skyrim.esm and its four masters (2272 quests, 7 Dec 2026):
// - a reference alias: a specific reference (ALFR), a unique actor (ALUA),
//   a reference of a location ref type in a location alias's location
//   (ALFA + ALRT), another quest's alias (ALEQ + ALEA), an object created
//   at or in another alias's reference (ALCO + ALCA), a reference linked to
//   another alias's reference (ALNA), a reference from the event that
//   starts the quest (ALFE), or any reference its conditions hold for;
// - a location alias: a specific location (ALFL), the location of a
//   reference alias's reference or its first parent with a keyword (ALFA +
//   KNAM), another quest's alias, a location from the starting event, or
//   any location its conditions hold for;
// - "Forced By Aliases": filled only when another alias that fills forces
//   its reference into it (ALFI);
// - none of these and no conditions: nothing fills it but a script
//   (ForceRefTo), and a required one stops the quest, as in the game.
// A search (a location's reference, a linked reference, conditions) skips
// what the alias may not take (MayTake) and takes the first match in form
// id order, or the nearest to the person the quest starts for when the
// alias says Closest.
std::optional<std::string> QuestGameObject::Fill(AliasGameObject& alias,
                                                 MpActor* startedBy)
{
  const auto& r = alias.GetRecord();
  auto& br = quests.GetWorldState().GetEspm().GetBrowser();
  auto& world = quests.GetAliasWorld();

  if (alias.IsLocationAlias()) {
    if (r.aliasForcedLocation) {
      const uint32_t id = record.ToGlobalId(r.aliasForcedLocation);
      auto lookup = br.LookupById(id);
      if (!lookup.rec || lookup.rec->GetType() != "LCTN") {
        return fmt::format("is forced to {:x}, which is not a location", id);
      }
      Put(alias, id);
      return std::nullopt;
    }
    if (r.externalAliasReference) {
      return FillExternal(alias);
    }
    if (r.hasReferenceAliasLocation) {
      const auto refAliasId = static_cast<int32_t>(r.referenceAliasLocation);
      auto refAlias = GetAlias(refAliasId);
      const uint32_t ref = refAlias ? refAlias->GetFilledId() : 0;
      if (!ref) {
        return fmt::format(
          "is the location of reference alias {}, which is empty", refAliasId);
      }
      const uint32_t keyword = r.keyword ? record.ToGlobalId(r.keyword) : 0;
      const uint32_t location = world.LocationOrParentWithKeyword(
        world.CurrentLocationOf(ref), keyword);
      if (!location) {
        return fmt::format("is the location of {:x} (reference alias {}){}, "
                           "and it has none",
                           ref, refAliasId,
                           keyword ? fmt::format(" with keyword {:x}", keyword)
                                   : std::string());
      }
      Put(alias, location);
      return std::nullopt;
    }
    if (r.fromEvent) {
      return kQuestsFromEventReason;
    }
    if (r.conditions.empty()) {
      return "has no fill and no conditions, so only a script fills it";
    }
    return FillFirstMatch(alias, world.Locations(), startedBy, "no location");
  }

  if (r.aliasForcedReference) {
    const uint32_t id = record.ToGlobalId(r.aliasForcedReference);
    // THORNSWOOD (Thornswood #9672). The player's own reference is the
    // person the quest starts for, as a condition that names it asks about
    // that person (QuestConditions). Odin's Latch Crack starts its quest
    // from its caster's effect and finds the locks near its alias for the
    // player.
    if (id == kQuestsPlayerRefId) {
      if (!startedBy) {
        return "is forced to the player's own reference, which is the "
               "person the quest starts for, and it starts for nobody";
      }
      Put(alias, startedBy->GetFormId());
      return std::nullopt;
    }
    auto lookup = br.LookupById(id);
    if (!lookup.rec ||
        (lookup.rec->GetType() != "REFR" && lookup.rec->GetType() != "ACHR")) {
      return fmt::format("is forced to {:x}, which is not a placed reference",
                         id);
    }
    Put(alias, id);
    return std::nullopt;
  }
  if (r.aliasUniqueActor) {
    const uint32_t baseId = record.ToGlobalId(r.aliasUniqueActor);
    const uint32_t refId = quests.FindUniqueActorReference(baseId);
    if (!refId) {
      return fmt::format("is the unique actor {:x}, who has no placed "
                         "reference",
                         baseId);
    }
    Put(alias, refId);
    return std::nullopt;
  }
  if (r.aliasCreatedObject) {
    return FillCreated(alias);
  }
  if (r.externalAliasReference) {
    return FillExternal(alias);
  }
  if (r.hasReferenceAliasLocation) {
    const auto locAliasId = static_cast<int32_t>(r.referenceAliasLocation);
    auto locAlias = GetAlias(locAliasId);
    const uint32_t location = locAlias ? locAlias->GetFilledId() : 0;
    if (!location) {
      return fmt::format(
        "is a reference of location alias {}'s location, which is empty",
        locAliasId);
    }
    const uint32_t refType =
      r.aliasReferenceType ? record.ToGlobalId(r.aliasReferenceType) : 0;
    return FillFirstMatch(
      alias, world.RefsOfTypeIn(location, refType), startedBy,
      fmt::format("no reference of location ref type {:x} in {:x}", refType,
                  location));
  }
  if (r.fromEvent) {
    return kQuestsFromEventReason;
  }
  if (r.hasNearAlias) {
    const auto nearAliasId = static_cast<int32_t>(r.nearAlias);
    auto nearAlias = GetAlias(nearAliasId);
    const uint32_t host = nearAlias ? nearAlias->GetFilledId() : 0;
    if (!host) {
      return fmt::format(
        "is a reference linked to alias {}'s reference, which is empty",
        nearAliasId);
    }
    return FillFirstMatch(alias, world.LinkedRefChildren(host), startedBy,
                          fmt::format("no reference linked to {:x} (alias {})",
                                      host, nearAliasId));
  }
  if (r.conditions.empty()) {
    return "has no fill and no conditions, so only a script fills it";
  }
  if (alias.HasFlag(espm::QUST::Alias::InLoadedArea)) {
    // The loaded area is the game's around its one player; on the server
    // it is around the person the quest starts for.
    if (!startedBy) {
      return "is filled from the loaded area, which is around the person "
             "the quest starts for, and it starts for nobody";
    }
    auto& worldState = quests.GetWorldState();
    const auto& pos = startedBy->GetPos();
    std::vector<uint32_t> nearby;
    for (auto refr : worldState.GetNeighborsByPosition(
           startedBy->GetCellOrWorld().ToFormId(worldState.espmFiles),
           static_cast<int16_t>(pos.x / 4096),
           static_cast<int16_t>(pos.y / 4096))) {
      nearby.push_back(refr->GetFormId());
    }
    std::sort(nearby.begin(), nearby.end());
    return FillFirstMatch(alias, nearby, startedBy,
                          "no reference in the loaded area");
  }
  return FillFirstMatch(alias, world.PersistentRefs(), startedBy,
                        "no persistent reference");
}

// THORNSWOOD (Thornswood #8375, #8404). An object created at another
// alias's reference (placed where it stands) or in it (put in its
// inventory as an item that is its own reference, Inventory::Entry::
// reference, which keeps it through every take, drop and pick-up). A
// leveled list is drawn once, as the game draws it. Made once: the quest's
// state, the alias's fill with it, is saved (Thornswood #8377), so a
// restart resumes the quest with this object rather than making another.
std::optional<std::string> QuestGameObject::FillCreated(AliasGameObject& alias)
{
  const auto& r = alias.GetRecord();
  auto& worldState = quests.GetWorldState();
  auto& br = worldState.GetEspm().GetBrowser();
  const char* how = r.createIn ? "in" : "at";

  if (!r.hasCreateAt) {
    return std::string("is created at no alias");
  }
  auto hostAlias = GetAlias(r.createAtAlias);
  const uint32_t hostId = hostAlias ? hostAlias->GetFilledId() : 0;
  if (!hostId) {
    return fmt::format("is created {} alias {}'s reference, which is empty",
                       how, r.createAtAlias);
  }
  auto host = std::dynamic_pointer_cast<MpObjectReference>(
    worldState.LookupFormById(hostId));
  if (!host || host->IsDeleted()) {
    return fmt::format("is created {} {:x} (alias {}), which the server has "
                       "no reference of",
                       how, hostId, r.createAtAlias);
  }

  const uint32_t namedId = record.ToGlobalId(r.aliasCreatedObject);
  uint32_t baseId = namedId;
  {
    const auto named = br.LookupById(namedId);
    if (named.rec && named.rec->GetType() == espm::LVLI::kType) {
      const auto drawn = LeveledListUtils::EvaluateListRecurse(
        br, named, 1, LeveledListUtils::kPlayerCharacterLevel, nullptr,
        &worldState.scriptAddedForms);
      if (drawn.empty()) {
        return fmt::format(
          "creates from leveled list {:x}, which gave nothing", namedId);
      }
      baseId = drawn.begin()->first;
    }
  }
  const auto base = br.LookupById(baseId);
  if (!base.rec) {
    return fmt::format("creates {:x}, which is no record", baseId);
  }
  const auto type = base.rec->GetType();
  const bool isItem = espm::utils::IsItem(type);
  if (r.createIn && !isItem) {
    return fmt::format("creates {:x} ({}) in {:x}, and only an item goes in "
                       "an inventory",
                       baseId, type.ToString(), hostId);
  }

  LocationalData where = { host->GetPos(), { 0, 0, 0 },
                           host->GetCellOrWorld() };
  std::unique_ptr<MpObjectReference> made;
  if (type == espm::NPC_::kType) {
    auto actor = new MpActor(where, host->GetCallbacks(), baseId);
    made.reset(actor);
    actor->SetSpawnPoint(where);
  } else {
    made.reset(new MpObjectReference(where, host->GetCallbacks(), baseId,
                                     type.ToString()));
  }
  const uint32_t madeId = worldState.GenerateFormId();
  worldState.AddForm(std::move(made), madeId);
  auto& object = worldState.GetFormAt<MpObjectReference>(madeId);

  Inventory::ExtraData own;
  own.reference = madeId;
  if (r.createIn) {
    // Out of the world from the start: it is in the inventory.
    object.Disable();
    host->EnsureBaseContainerAdded(worldState.GetEspm());
    host->AddItems({ Inventory::Entry(baseId, 1, own) });
  } else {
    if (isItem) {
      object.SetPickupExtra(own);
      worldState.SetItemHolder(madeId, 0);
    }
    object.ForceSubscriptionsUpdate();
  }
  spdlog::info("{}: {} created {:x} {} {:x} as {:x}", GetStringID(),
               alias.GetStringID(), baseId, how, hostId, madeId);
  created.push_back(madeId);
  Put(alias, madeId);
  return std::nullopt;
}

void QuestGameObject::DeleteCreated()
{
  for (auto madeId : created) {
    DeleteMade(madeId, "as the quest did not start");
  }
  created.clear();
}

void QuestGameObject::DeleteMade(uint32_t madeId, const char* why)
{
  auto& worldState = quests.GetWorldState();
  auto made = std::dynamic_pointer_cast<MpObjectReference>(
    worldState.LookupFormById(madeId));
  if (!made || made->IsDeleted()) {
    return;
  }
  const uint32_t holderId = worldState.GetItemHolder(madeId).value_or(0);
  auto holder = holderId ? std::dynamic_pointer_cast<MpObjectReference>(
                             worldState.LookupFormById(holderId))
                         : nullptr;
  if (holder) {
    // Taken out of the inventory it was created in to nowhere, which
    // deletes it (MpObjectReference::NoteLostItems).
    for (auto& entry : holder->GetInventory().entries) {
      if (entry.reference == madeId) {
        holder->RemoveItems({ entry });
        break;
      }
    }
  }
  if (!made->IsDeleted()) {
    worldState.ForgetItemHolder(madeId);
    made->Delete();
  }
  spdlog::info("{}: created {:x} is deleted, {}", GetStringID(), madeId, why);
}

std::optional<std::string> QuestGameObject::FillExternal(
  AliasGameObject& alias)
{
  const auto& r = alias.GetRecord();
  const uint32_t otherId = record.ToGlobalId(r.externalAliasReference);
  const auto otherAliasId = static_cast<int32_t>(r.externalAlias);
  auto other = quests.Get(otherId);
  if (!other) {
    return fmt::format("is quest {:x}'s alias {}, and {:x} is not a quest",
                       otherId, otherAliasId, otherId);
  }
  if (!other->IsRunning()) {
    return fmt::format("is {}'s alias {}, and that quest is not running",
                       other->GetStringID(), otherAliasId);
  }
  auto otherAlias = other->GetAlias(otherAliasId);
  if (!otherAlias || !otherAlias->GetFilledId()) {
    return fmt::format("is {}'s alias {}, which is empty",
                       other->GetStringID(), otherAliasId);
  }
  Put(alias, otherAlias->GetFilledId());
  return std::nullopt;
}

std::optional<std::string> QuestGameObject::FillFirstMatch(
  AliasGameObject& alias, const std::vector<uint32_t>& candidates,
  MpActor* startedBy, const std::string& whatWasSearched)
{
  const auto& conditionList = alias.GetRecord().conditions;
  auto& conditions = quests.GetConditions();
  const bool closest = startedBy && alias.HasFlag(espm::QUST::Alias::Closest);
  auto& worldState = quests.GetWorldState();

  uint32_t found = 0;
  float foundDistance = 0.f;
  for (auto id : candidates) {
    const auto answer = conditions.Evaluate(
      *this, conditionList, { id, alias.IsLocationAlias() }, startedBy);
    if (answer.kind == QuestConditions::Answer::Kind::kUnknown) {
      return fmt::format("has conditions the server can't test: {}",
                         answer.why);
    }
    if (answer.kind == QuestConditions::Answer::Kind::kFails ||
        !MayTake(alias, id)) {
      continue;
    }
    if (!closest) {
      found = id;
      break;
    }
    auto refr =
      dynamic_cast<MpObjectReference*>(worldState.LookupFormById(id).get());
    if (!refr || refr->GetCellOrWorld() != startedBy->GetCellOrWorld()) {
      continue;
    }
    const float distance = (refr->GetPos() - startedBy->GetPos()).Length();
    if (!found || distance < foundDistance) {
      found = id;
      foundDistance = distance;
    }
  }
  if (!found) {
    return fmt::format("found {} that its conditions hold for and it may "
                       "take",
                       whatWasSearched);
  }
  Put(alias, found);
  return std::nullopt;
}

bool QuestGameObject::MayTake(AliasGameObject& alias, uint32_t id)
{
  using Flags = espm::QUST::Alias::AliasFlags;
  if (!alias.HasFlag(Flags::AllowReuseInQuest)) {
    for (auto& other : aliases) {
      if (other.get() != &alias && other->GetFilledId() == id) {
        return false;
      }
    }
  }
  if (auto reserver = quests.ReservedBy(id)) {
    if (reserver->GetQuest() != this && !alias.HasFlag(Flags::AllowReserved)) {
      return false;
    }
  }
  if (alias.IsLocationAlias()) {
    return true;
  }

  auto& worldState = quests.GetWorldState();
  auto refr =
    dynamic_cast<MpObjectReference*>(worldState.LookupFormById(id).get());
  if (refr) {
    if (refr->IsDeleted()) {
      return false;
    }
    if (refr->IsDisabled() && !alias.HasFlag(Flags::AllowDisabled)) {
      return false;
    }
    auto actor = refr->AsActor();
    if (actor && actor->IsDead() && !alias.HasFlag(Flags::AllowDead)) {
      return false;
    }
    return true;
  }

  // Not a form the server loads (it skips a reference that starts
  // disabled): the record says.
  auto lookup = worldState.GetEspm().GetBrowser().LookupById(id);
  if (!lookup.rec) {
    return false;
  }
  constexpr uint32_t kInitiallyDisabled = 0x800;
  constexpr uint32_t kStartsDead = 0x200;
  if (((lookup.rec->GetFlags() & kInitiallyDisabled) ||
       worldState.IsDisabledNow(id)) &&
      !alias.HasFlag(Flags::AllowDisabled)) {
    return false;
  }
  if (lookup.rec->GetType() == "ACHR" &&
      (lookup.rec->GetFlags() & kStartsDead) &&
      !alias.HasFlag(Flags::AllowDead)) {
    return false;
  }
  return true;
}

void QuestGameObject::Put(AliasGameObject& alias, uint32_t id)
{
  // Saved once with the start (Thornswood #8377), not fill by fill.
  alias.SetFilled(id);
  const auto& r = alias.GetRecord();
  if (r.hasForcedIntoAlias) {
    if (auto target = GetAlias(static_cast<int32_t>(r.forcedIntoAlias))) {
      target->SetFilled(id);
    }
  }
}

std::vector<std::string> QuestGameObject::ScriptNames(
  const std::vector<std::shared_ptr<ActivePexInstance>>& instances) const
{
  std::vector<std::string> res;
  for (auto& instance : instances) {
    res.push_back(instance->GetSourcePexName());
  }
  return res;
}

void QuestGameObject::AttachQuestScripts()
{
  auto& worldState = quests.GetWorldState();
  auto& cache = worldState.GetEspmCache();
  espm::ScriptData scriptData;
  record.rec->GetScriptData(&scriptData, cache);
  if (scriptData.scripts.empty()) {
    return;
  }

  auto& vm = worldState.GetPapyrusVm();
  std::vector<VirtualMachine::ScriptInfo> infos;
  for (auto& script : scriptData.scripts) {
    auto missing = FindMissingScript(vm, script.scriptName);
    if (!missing.empty()) {
      if (worldState.FirstAskForMissingScript(missing)) {
        spdlog::warn("{}: script '{}' not found in the script storage "
                     "(said once per script)",
                     GetStringID(), missing);
      }
      continue;
    }
    infos.push_back(
      { script.scriptName,
        std::make_shared<ScriptVariablesHolder>(
          script.scriptName, record, espm::LookupResult(),
          &worldState.GetEspm().GetBrowser(), &cache, &worldState) });
  }
  vm.AddObject(self.lock(), infos);
  // THORNSWOOD (Thornswood #8402). What they held before a restart.
  if (savedScripts) {
    SetSavedScripts(scripts, *savedScripts);
    if (savedScripts->updateDue) {
      quests.ArmUpdate(self.lock(), savedScripts->updateDue,
                       savedScripts->updateInterval);
    }
  }
}

void QuestGameObject::AttachAliasScripts(AliasGameObject& alias)
{
  auto& worldState = quests.GetWorldState();
  auto& cache = worldState.GetEspmCache();
  auto& vm = worldState.GetPapyrusVm();

  for (auto& aliasScripts : fragments.aliases) {
    if (aliasScripts.aliasId != alias.GetId()) {
      continue;
    }
    std::vector<VirtualMachine::ScriptInfo> infos;
    for (auto& script : aliasScripts.scriptData.scripts) {
      auto missing = FindMissingScript(vm, script.scriptName);
      if (!missing.empty()) {
        if (worldState.FirstAskForMissingScript(missing)) {
          spdlog::warn("{}: script '{}' not found in the script storage "
                       "(said once per script)",
                       alias.GetStringID(), missing);
        }
        continue;
      }
      infos.push_back({ script.scriptName,
                        std::make_shared<ScriptVariablesHolder>(
                          script, record, &worldState.GetEspm().GetBrowser(),
                          &cache, &worldState) });
    }
    vm.AddObject(GetAlias(alias.GetId()), infos);
  }
  // THORNSWOOD (Thornswood #8402). What they held before a restart.
  auto saved = savedAliasScripts.find(alias.GetId());
  if (saved != savedAliasScripts.end()) {
    SetSavedScripts(alias.scripts, saved->second);
    if (saved->second.updateDue) {
      quests.ArmUpdate(GetAlias(alias.GetId()), saved->second.updateDue,
                       saved->second.updateInterval);
    }
  }
}

bool QuestGameObject::Start(MpActor* startedBy)
{
  if (running) {
    Resume();
    return true;
  }

  using Flags = espm::QUST::Alias::AliasFlags;
  auto refuse = [&](AliasGameObject& alias, const std::string& whyNot) {
    spdlog::info("{} did not start: its required {} {}", GetStringID(),
                 alias.GetStringID(), whyNot);
    for (auto& filled : aliases) {
      filled->SetFilled(0);
    }
    DeleteCreated();
    return false;
  };

  created.clear();
  {
    // A fill reads the references it may take, persistent ones from across
    // the world among them, and loads them to read them. Loading one is not
    // somebody arriving near it, so the chunks around it stay unloaded
    // (Thornswood #8375: the start-game fills loaded most of the world).
    WorldState::ChunkDiscoveryDeferral readOnly(quests.GetWorldState());
    for (auto& alias : aliases) {
      // An alias another alias forced its reference into (ALFI) is filled
      // already; one "Forced By Aliases" is filled by nothing else.
      if (alias->GetFilledId() ||
          (!alias->IsLocationAlias() &&
           alias->HasFlag(Flags::ForcedByAliases))) {
        continue;
      }
      auto whyNot = Fill(*alias, startedBy);
      if (!whyNot) {
        continue;
      }
      if (alias->IsOptional()) {
        spdlog::debug("{}: optional {} is left empty, it {}", GetStringID(),
                      alias->GetStringID(), *whyNot);
        continue;
      }
      return refuse(*alias, *whyNot);
    }
    for (auto& alias : aliases) {
      if (!alias->GetFilledId() && !alias->IsOptional()) {
        return refuse(*alias,
                      "is filled only by another alias forcing its reference "
                      "into it, and none did");
      }
    }
  }

  running = true;
  for (auto& alias : aliases) {
    if (alias->GetFilledId() &&
        alias->HasFlag(Flags::ReservesLocationOrReference)) {
      quests.Reserve(alias.get(), alias->GetFilledId());
    }
  }
  Save();

  const bool firstStart = !scriptsAttached;
  // THORNSWOOD (Thornswood #8402). Its own scripts ran before a restart:
  // they take back what they held and had their OnInit then. Its aliases'
  // are this start's, new.
  const bool scriptsRestored =
    firstStart && savedScripts && !savedScripts->scripts.empty();
  savedAliasScripts.clear();
  if (firstStart) {
    AttachQuestScripts();
    scriptsAttached = true;
  }
  for (auto& alias : aliases) {
    alias->scripts.clear();
    AttachAliasScripts(*alias);
  }

  spdlog::info("{} started on the server, its scripts [{}]", GetStringID(),
               fmt::join(ScriptNames(scripts), ", "));
  for (auto& alias : aliases) {
    if (alias->scripts.empty()) {
      continue;
    }
    spdlog::info("{} holds {}, its scripts [{}]", alias->GetStringID(),
                 alias->GetFilledId()
                   ? fmt::format("{:x}", alias->GetFilledId())
                   : std::string("nothing"),
                 fmt::join(ScriptNames(alias->scripts), ", "));
  }

  auto selfPtr = self.lock();
  if (firstStart && !scriptsRestored) {
    quests.SendEvent(selfPtr, "OnInit", {}, startedBy);
  }
  for (auto& alias : aliases) {
    if (!alias->scripts.empty()) {
      quests.SendEvent(alias, "OnInit", {}, startedBy);
    }
  }

  for (auto& stage : stages) {
    if (stage.journalIndex &&
        (stage.journalIndex->flags &
         espm::QUST::QuestStage::JournalIndex::StartUpStage)) {
      SetStage(stage.journalIndex->index, startedBy);
      break;
    }
  }

  return running;
}

void QuestGameObject::Resume()
{
  if (!resumePending) {
    return;
  }
  resumePending = false;

  // THORNSWOOD (Thornswood #8402). Scripts saved before the restart take
  // back what they held and had their OnInit then.
  auto restored = [](const SavedScripts* saved) {
    return saved && !saved->scripts.empty();
  };
  const bool questRestored =
    !scriptsAttached && restored(savedScripts ? &*savedScripts : nullptr);
  std::set<int32_t> aliasesRestored;
  for (auto& [aliasId, saved] : savedAliasScripts) {
    if (restored(&saved)) {
      aliasesRestored.insert(aliasId);
    }
  }

  if (!scriptsAttached) {
    AttachQuestScripts();
    scriptsAttached = true;
  }
  for (auto& alias : aliases) {
    alias->scripts.clear();
    AttachAliasScripts(*alias);
  }

  spdlog::info("{} resumed on the server at stage {}, its scripts [{}]",
               GetStringID(), currentStage,
               fmt::join(ScriptNames(scripts), ", "));
  for (auto& alias : aliases) {
    if (alias->scripts.empty()) {
      continue;
    }
    spdlog::info("{} holds {}, its scripts [{}]", alias->GetStringID(),
                 alias->GetFilledId()
                   ? fmt::format("{:x}", alias->GetFilledId())
                   : std::string("nothing"),
                 fmt::join(ScriptNames(alias->scripts), ", "));
  }

  auto selfPtr = self.lock();
  if (!questRestored) {
    quests.SendEvent(selfPtr, "OnInit", {}, nullptr);
  }
  for (auto& alias : aliases) {
    if (!alias->scripts.empty() && !aliasesRestored.count(alias->GetId())) {
      quests.SendEvent(alias, "OnInit", {}, nullptr);
    }
  }
}

QuestState QuestGameObject::GetState() const
{
  const auto& espmFiles = quests.GetWorldState().espmFiles;
  QuestState state;
  state.running = running;
  state.completed = completed;
  state.currentStage = currentStage;
  state.stagesDone.assign(stagesDone.begin(), stagesDone.end());
  for (auto& alias : aliases) {
    if (alias->GetFilledId()) {
      state.aliasFills.emplace_back(
        alias->GetId(), FormDesc::FromFormId(alias->GetFilledId(), espmFiles));
    }
  }
  std::sort(state.aliasFills.begin(), state.aliasFills.end(),
            [](auto& a, auto& b) { return a.first < b.first; });

  // THORNSWOOD (Thornswood #8402). Its scripts' variables, states and
  // single updates: the quest's own once they ran, and its aliases' while
  // it runs. Scripts not attached since the restart keep what was saved.
  if (scriptsAttached) {
    const auto update = quests.GetUpdate(this);
    auto own = GetSavedScripts(scripts, savedScripts, update.dueMs);
    own.updateInterval = update.intervalMs;
    if (!own.IsEmpty()) {
      state.scripts = std::move(own);
    }
  } else {
    state.scripts = savedScripts;
  }
  if (running) {
    for (auto& alias : aliases) {
      auto saved = savedAliasScripts.find(alias->GetId());
      std::optional<SavedScripts> earlier;
      if (saved != savedAliasScripts.end()) {
        // Resume arms the alias's timer. Until then the live timer table
        // is empty even when the alias has an update waiting.
        if (resumePending) {
          state.aliasScripts.emplace_back(alias->GetId(), saved->second);
          continue;
        }
        earlier = saved->second;
      }
      const auto update = quests.GetUpdate(alias.get());
      auto aliasScripts =
        GetSavedScripts(alias->scripts, earlier, update.dueMs);
      aliasScripts.updateInterval = update.intervalMs;
      if (!aliasScripts.IsEmpty()) {
        state.aliasScripts.emplace_back(alias->GetId(),
                                        std::move(aliasScripts));
      }
    }
    std::sort(state.aliasScripts.begin(), state.aliasScripts.end(),
              [](auto& a, auto& b) { return a.first < b.first; });
  }
  return state;
}

void QuestGameObject::ApplySaved(const QuestState& state)
{
  const auto& espmFiles = quests.GetWorldState().espmFiles;
  running = state.running;
  completed = state.completed;
  currentStage = state.currentStage;
  stagesDone =
    std::set<int32_t>(state.stagesDone.begin(), state.stagesDone.end());
  resumePending = running;
  // THORNSWOOD (Thornswood #8402). Given to the scripts when they are
  // attached.
  savedScripts = state.scripts;
  savedAliasScripts.clear();
  for (auto& [aliasId, saved] : state.aliasScripts) {
    savedAliasScripts[aliasId] = saved;
  }
  lastSaved = state;
  for (auto& [aliasId, filledBy] : state.aliasFills) {
    auto alias = GetAlias(aliasId);
    if (!alias) {
      // The quest's record no longer has that alias (its plugin changed),
      // so nothing can be in it; the next save of the quest leaves it out.
      spdlog::warn("{}: its saved alias {} is not the quest's any more, "
                   "{} is not put back in it",
                   GetStringID(), aliasId, filledBy.ToString());
      continue;
    }
    alias->SetFilled(filledBy.ToFormId(espmFiles));
  }
  // A running quest holds the reservations its fills made when it started
  // (Thornswood #8375), so the quests that start after it pass them by.
  if (running) {
    using Flags = espm::QUST::Alias::AliasFlags;
    for (auto& alias : aliases) {
      if (alias->GetFilledId() &&
          alias->HasFlag(Flags::ReservesLocationOrReference)) {
        quests.Reserve(alias.get(), alias->GetFilledId());
      }
    }
  }
}

void QuestGameObject::Save()
{
  quests.Save(*this);
}

void QuestGameObject::CompleteQuest()
{
  completed = true;
  Save();
}

void QuestGameObject::Stop()
{
  if (!running) {
    return;
  }
  running = false;
  resumePending = false;
  quests.ReleaseReservations(this);
  // Thornswood #9664. A quest that stops waits on no update, nor do its
  // aliases, as in the game.
  quests.UnregisterForUpdate(this);
  for (auto& alias : aliases) {
    quests.UnregisterForUpdate(alias.get());
    alias->SetFilled(0);
    alias->scripts.clear();
  }
  spdlog::info("{} stopped", GetStringID());
  Save();
}

void QuestGameObject::Reset()
{
  const bool wasRunning = running;
  Stop();
  stagesDone.clear();
  currentStage = 0;
  completed = false;
  scripts.clear();
  scriptsAttached = false;
  // THORNSWOOD (Thornswood #8402). Reset starts its scripts anew: nothing
  // they held is kept.
  savedScripts.reset();
  quests.UnregisterForUpdate(this);
  Save();
  if (wasRunning) {
    Start(nullptr);
  }
}

void QuestGameObject::PutBack(const std::set<uint32_t>& rooms)
{
  if (GetState() == QuestState()) {
    return; // it has not run since it was last put back
  }

  auto& worldState = quests.GetWorldState();
  const auto goesWithTheRooms = [&](uint32_t madeId) {
    auto made = std::dynamic_pointer_cast<MpObjectReference>(
      worldState.LookupFormById(madeId));
    if (!made || made->IsDeleted()) {
      return false;
    }
    if (const auto actor = made->AsActor()) {
      return actor->GetProfileId() < 0;
    }
    auto where = made;
    if (const auto holderId = worldState.GetItemHolder(madeId).value_or(0)) {
      where = std::dynamic_pointer_cast<MpObjectReference>(
        worldState.LookupFormById(holderId));
      const auto carrier = where ? where->AsActor() : nullptr;
      if (!where || (carrier && carrier->GetProfileId() >= 0)) {
        return false;
      }
    }
    return rooms.count(
             where->GetCellOrWorld().ToFormId(worldState.espmFiles)) > 0;
  };

  // Its aliases are emptied as it stops, so what they created is read first.
  // They hold it over a restart too, which the list of a start does not.
  std::vector<uint32_t> goes;
  for (auto& alias : aliases) {
    const uint32_t id = alias->GetFilledId();
    if (alias->GetRecord().hasCreateAt && id >= 0xff000000 &&
        goesWithTheRooms(id)) {
      goes.push_back(id);
    }
  }
  Stop();
  Reset();
  for (const uint32_t id : goes) {
    DeleteMade(id, "as the quest is put back with its rooms");
  }
}

bool QuestGameObject::SetStage(int32_t stage, MpActor* setBy)
{
  auto found = std::find_if(stages.begin(), stages.end(), [&](auto& s) {
    return s.journalIndex && s.journalIndex->index == stage;
  });
  if (found == stages.end()) {
    spdlog::warn("{} has no stage {} to set", GetStringID(), stage);
    return false;
  }

  if (!running && !Start(setBy)) {
    return false;
  }

  const bool repeats = data.questData &&
    (data.questData->mainFlags &
     espm::QUST::QuestData::MainFlags::AllowRepeatedStages);
  if (IsStageDone(stage) && !repeats) {
    return false;
  }

  currentStage = stage;
  stagesDone.insert(stage);
  spdlog::info("{} is at stage {}", GetStringID(), stage);
  Save();

  // Every log entry whose conditions hold runs its fragment, in the
  // record's order (Thornswood #8376). The conditions are read as each
  // entry comes up, so an earlier entry's fragment can change a later
  // entry's answer, as in the game.
  auto& conditions = quests.GetConditions();
  const auto& entries = found->logEntries;
  for (size_t i = 0; i < entries.size(); ++i) {
    const auto answer =
      conditions.Evaluate(*this, entries[i].conditions,
                          { setBy ? setBy->GetFormId() : 0, false }, setBy);
    if (answer.kind == QuestConditions::Answer::Kind::kFails) {
      continue;
    }
    if (answer.kind == QuestConditions::Answer::Kind::kUnknown) {
      spdlog::error("{} stage {}: log entry {} is not run, the server can't "
                    "tell whether it holds: {}",
                    GetStringID(), stage, i, answer.why);
      continue;
    }
    RunFragment(stage, static_cast<int32_t>(i), setBy);
    if (entries[i].logFlags &
        espm::QUST::QuestStage::QuestLogEntry::CompleteQuest) {
      CompleteQuest();
    }
  }

  if (found->journalIndex->flags &
      espm::QUST::QuestStage::JournalIndex::ShutDownStage) {
    Stop();
  }
  return true;
}

void QuestGameObject::RunFragment(int32_t stage, int32_t logIndex,
                                  MpActor* actor)
{
  for (auto& fragment : fragments.stages) {
    if (fragment.stage != stage || fragment.logIndex != logIndex) {
      continue;
    }
    const bool attached =
      std::any_of(scripts.begin(), scripts.end(), [&](auto& instance) {
        return !Utils::stricmp(instance->GetSourcePexName().data(),
                               fragment.scriptName.data());
      });
    if (!attached) {
      // Its script is not in the script storage, which the quest's start
      // said already.
      continue;
    }
    spdlog::info("{} runs stage {}'s fragment {}.{}", GetStringID(), stage,
                 fragment.scriptName, fragment.fragmentName);
    std::vector<VarValue> args;
    quests.GetWorldState().CallScriptObjectMethod(
      this, fragment.fragmentName.data(), args, actor);
  }
}

std::optional<VarValue> QuestGameObject::GetScriptVariable(
  const std::string& name)
{
  auto& vm = quests.GetWorldState().GetPapyrusVm();
  for (auto& script : scripts) {
    // A script, then the one it extends, each with its own variables.
    for (auto instance = script; instance && instance->IsValid();
         instance = instance->GetParentInstance()) {
      auto pex = vm.GetPexByName(instance->GetSourcePexName());
      auto loaded = pex.fn ? pex.fn() : nullptr;
      if (!loaded || loaded->objectTable.empty()) {
        continue;
      }
      const auto& variables = loaded->objectTable[0].variables;
      const bool declared =
        std::any_of(variables.begin(), variables.end(), [&](auto& variable) {
          return !Utils::stricmp(variable.name.data(), name.data());
        });
      if (declared) {
        return instance->GetVariableValueByName(nullptr, name);
      }
    }
  }
  return std::nullopt;
}

const std::vector<std::shared_ptr<ActivePexInstance>>&
QuestGameObject::ListActivePexInstances() const
{
  return scripts;
}

void QuestGameObject::AddScript(
  std::shared_ptr<ActivePexInstance> script) noexcept
{
  scripts.push_back(script);
}

Quests::Quests(WorldState& worldState_)
  : worldState(worldState_)
  , conditions(*this)
{
}

Quests::~Quests() = default;

QuestAliasWorld& Quests::GetAliasWorld()
{
  if (!aliasWorld) {
    aliasWorld = std::make_unique<QuestAliasWorld>(worldState);
  }
  return *aliasWorld;
}

AliasGameObject* Quests::ReservedBy(uint32_t id) const
{
  auto it = reservations.find(id);
  return it == reservations.end() ? nullptr : it->second;
}

void Quests::Reserve(AliasGameObject* alias, uint32_t id)
{
  reservations.emplace(id, alias);
}

void Quests::ReleaseReservations(QuestGameObject* quest)
{
  for (auto it = reservations.begin(); it != reservations.end();) {
    if (it->second->GetQuest() == quest) {
      it = reservations.erase(it);
    } else {
      ++it;
    }
  }
}

std::shared_ptr<QuestGameObject> Quests::Get(uint32_t questFormId)
{
  auto it = quests.find(questFormId);
  if (it != quests.end()) {
    return it->second;
  }
  if (!worldState.HasEspm()) {
    return nullptr;
  }
  auto lookup = worldState.GetEspm().GetBrowser().LookupById(questFormId);
  if (!lookup.rec || lookup.rec->GetType() != espm::QUST::kType) {
    return nullptr;
  }
  auto quest = std::make_shared<QuestGameObject>(*this, lookup);
  quest->self = quest;
  quests[questFormId] = quest;
  auto saved = savedStates.find(questFormId);
  if (saved != savedStates.end()) {
    quest->ApplySaved(saved->second);
  }
  return quest;
}

void Quests::LoadSaved(uint32_t questFormId, const QuestState& state)
{
  if (questsStarted) {
    throw std::runtime_error(
      fmt::format("Quests::LoadSaved - quest {:x}'s saved state came after "
                  "the quests started",
                  questFormId));
  }
  savedStates[questFormId] = state;

  // A script property of a reference loaded before this change form can
  // have made the quest's object already. Nothing runs a quest before the
  // quests start, so it is still as its record makes it and takes the
  // saved state as a new one would.
  auto it = quests.find(questFormId);
  if (it != quests.end()) {
    auto& quest = *it->second;
    if (quest.running || quest.completed || quest.scriptsAttached ||
        !quest.stagesDone.empty()) {
      throw std::runtime_error(
        fmt::format("Quests::LoadSaved - {} changed before its saved state "
                    "was loaded",
                    quest.GetStringID()));
    }
    quest.ApplySaved(state);
  }
}

void Quests::LetGoOfReusedItemIds()
{
  for (auto& [questFormId, state] : savedStates) {
    const auto quest = Get(questFormId);
    if (!quest) {
      continue;
    }
    for (auto& alias : quest->GetAliases()) {
      const uint32_t id = alias->GetFilledId();
      if (id < 0xff000000 || !alias->GetRecord().hasCreateAt) {
        continue;
      }
      const auto made = std::dynamic_pointer_cast<MpObjectReference>(
        worldState.LookupFormById(id));
      // An item it created is in an inventory or lies in the world, an actor
      // is nobody's character, and anything else was never left out.
      const auto base = worldState.GetEspm().GetBrowser().LookupById(
        quest->ToGlobalId(alias->GetRecord().aliasCreatedObject));
      const bool createdItem = base.rec &&
        (espm::utils::IsItem(base.rec->GetType()) ||
         base.rec->GetType() == espm::LVLI::kType);
      const auto actor = made ? made->AsActor() : nullptr;
      if (createdItem ? made && !actor && worldState.GetItemHolder(id)
                      : made && (!actor || actor->GetProfileId() < 0)) {
        continue;
      }
      spdlog::warn("{} lets go of {:x}, which a restart had let go of",
                   alias->GetStringID(), id);
      alias->Clear();
    }
  }
}

void Quests::Save(const QuestGameObject& quest)
{
  MpChangeForm changeForm;
  changeForm.recType = MpChangeForm::QUST;
  changeForm.formDesc =
    FormDesc::FromFormId(quest.GetFormId(), worldState.espmFiles);
  changeForm.baseDesc = changeForm.formDesc;
  changeForm.quest = quest.GetState();
  quest.lastSaved = changeForm.quest;
  worldState.RequestQuestSave(std::move(changeForm));
}

void Quests::SaveScriptsIfChanged(IGameObject* object)
{
  auto quest = OwnerQuest(object);
  if (!quest) {
    return;
  }
  // One never saved is as its record makes it, so it is saved only once it
  // differs from that. StartQuests makes an object for every quest in the
  // plugins, and saving those that never ran would write them all at every
  // stop, and keep a quest that starts with the game but could not start
  // from being tried again after the restart.
  const auto now = quest->GetState();
  if (quest->lastSaved ? *quest->lastSaved != now : now != QuestState()) {
    Save(*quest);
  }
}

void Quests::SaveAllScriptsIfChanged()
{
  for (auto& [id, quest] : quests) {
    SaveScriptsIfChanged(quest.get());
  }
}

QuestGameObject* Quests::OwnerQuest(IGameObject* object)
{
  if (auto alias = dynamic_cast<AliasGameObject*>(object)) {
    return alias->GetQuest();
  }
  return dynamic_cast<QuestGameObject*>(object);
}

Quests::UpdateTimer Quests::GetUpdate(const IGameObject* object) const
{
  auto it = updateTimers.find(const_cast<IGameObject*>(object));
  return it == updateTimers.end() ? UpdateTimer{} : it->second;
}

void Quests::StartQuests()
{
  if (questsStarted || !worldState.HasEspm()) {
    return;
  }
  questsStarted = true;

  size_t resumed = 0, saved = 0;
  for (auto& [id, state] : savedStates) {
    ++saved;
    if (!state.running) {
      continue;
    }
    auto quest = Get(id);
    if (!quest) {
      spdlog::warn("Quests: saved quest {:x} is not a quest in the loaded "
                   "plugins, it is not resumed",
                   id);
      continue;
    }
    quest->Resume();
    ++resumed;
  }

  std::vector<uint32_t> ids;
  for (auto& lookup :
       worldState.GetEspm().GetBrowser().GetDistinctRecordsByType(
         espm::QUST::kType)) {
    ids.push_back(lookup.ToGlobalId(lookup.rec->GetId()));
  }
  std::sort(ids.begin(), ids.end());

  const size_t npcsBefore = worldState.GetLoadedNpcIds().size();
  size_t startGameEnabled = 0, started = 0;
  for (auto id : ids) {
    auto quest = Get(id);
    if (!quest || !quest->IsStartGameEnabled()) {
      continue;
    }
    ++startGameEnabled;
    if (savedStates.count(id)) {
      // Its saved state says what it is now: running (resumed above),
      // stopped, or done.
      continue;
    }
    if (quest->Start(nullptr)) {
      ++started;
    }
  }
  spdlog::info("Quests: {} of the {} saved quests resumed, {} of the {} "
               "quests that start with the game started on the server; their "
               "fills loaded {} NPCs",
               resumed, saved, started, startGameEnabled,
               worldState.GetLoadedNpcIds().size() - npcsBefore);
}

std::vector<std::shared_ptr<AliasGameObject>> Quests::AliasesHolding(
  uint32_t formId) const
{
  std::vector<std::shared_ptr<AliasGameObject>> res;
  auto it = holders.find(formId);
  if (it == holders.end()) {
    return res;
  }
  for (auto alias : it->second) {
    if (auto shared = alias->GetQuest()->GetAlias(alias->GetId())) {
      res.push_back(shared);
    }
  }
  return res;
}

bool Quests::IsQuestObject(uint32_t formId) const
{
  for (auto& alias : AliasesHolding(formId)) {
    if (alias->GetQuest()->IsRunning() && !alias->IsLocationAlias() &&
        alias->HasFlag(espm::QUST::Alias::QuestObject)) {
      return true;
    }
  }
  return false;
}

bool Quests::HasQuestObject(const std::vector<Inventory::Entry>& items) const
{
  for (auto& item : items) {
    if (item.reference && item.count && IsQuestObject(*item.reference)) {
      return true;
    }
  }
  return false;
}

uint32_t Quests::FindUniqueActorReference(uint32_t baseId)
{
  if (!uniqueActorRefs) {
    uniqueActorRefs.emplace();
    auto& cache = worldState.GetEspmCache();
    for (auto& lookup :
         worldState.GetEspm().GetBrowser().GetDistinctRecordsByType(
           espm::REFR::kType)) {
      if (lookup.rec->GetType() != espm::ACHR::kType) {
        continue;
      }
      auto achr = espm::Convert<espm::ACHR>(lookup.rec);
      const auto base = lookup.ToGlobalId(achr->GetData(cache).baseId);
      uniqueActorRefs->emplace(base, lookup.ToGlobalId(lookup.rec->GetId()));
    }
  }
  auto it = uniqueActorRefs->find(baseId);
  return it == uniqueActorRefs->end() ? 0 : it->second;
}

void Quests::SendEvent(const std::shared_ptr<IGameObject>& object,
                       const char* eventName,
                       const std::vector<VarValue>& args, MpActor* eventActor)
{
  worldState.SendScriptObjectEvent(object, eventName, args, nullptr,
                                   eventActor);
}

void Quests::RegisterForSingleUpdate(
  const std::shared_ptr<IGameObject>& object, double seconds)
{
  RegisterUpdate(object, seconds, false);
}

void Quests::RegisterForUpdate(const std::shared_ptr<IGameObject>& object,
                               double seconds)
{
  RegisterUpdate(object, seconds, true);
}

int64_t Quests::TimerNowMs() const
{
  return std::chrono::duration_cast<std::chrono::milliseconds>(
           worldState.GetTimerNow().time_since_epoch())
    .count();
}

void Quests::RegisterUpdate(const std::shared_ptr<IGameObject>& object,
                            double seconds, bool repeats)
{
  const auto wait = SavedScripts::UpdateMs(seconds, repeats);
  ArmUpdate(object, TimerNowMs() + wait, repeats ? wait : 0);
  // Saved now, so a restart before it comes still sends it.
  if (auto quest = OwnerQuest(object.get())) {
    Save(*quest);
  }
}

void Quests::ArmUpdate(const std::shared_ptr<IGameObject>& object,
                       int64_t dueMs, int64_t intervalMs)
{
  UnregisterForUpdate(object.get());
  const int64_t now = TimerNowMs();
  uint32_t timerId = 0;
  auto promise = worldState.SetTimer(
    std::chrono::milliseconds(std::max<int64_t>(
      0, SavedScripts::NextUpdate(dueMs, intervalMs, now) - now)),
    &timerId);
  updateTimers[object.get()] = { timerId, dueMs, intervalMs };
  std::weak_ptr<IGameObject> weak = object;
  promise.Then([this, weak, timerId](const Viet::Void&) {
    auto object = weak.lock();
    if (!object) {
      return;
    }
    auto it = updateTimers.find(object.get());
    if (it == updateTimers.end() || it->second.timerId != timerId) {
      return;
    }
    const auto update = it->second;
    updateTimers.erase(it);
    // The next one waits before this one is sent, so its OnUpdate can stop
    // them or register another.
    if (update.intervalMs) {
      ArmUpdate(object, update.dueMs, update.intervalMs);
    }
    SendEvent(object, "OnUpdate", {}, nullptr);
  });
}

void Quests::UnregisterForUpdate(IGameObject* object)
{
  auto it = updateTimers.find(object);
  if (it != updateTimers.end()) {
    worldState.RemoveTimer(it->second.timerId);
    updateTimers.erase(it);
  }
}

void Quests::OnFilled(AliasGameObject* alias, uint32_t oldId, uint32_t newId)
{
  if (oldId) {
    auto& list = holders[oldId];
    list.erase(std::remove(list.begin(), list.end(), alias), list.end());
    if (list.empty()) {
      holders.erase(oldId);
    }
  }
  if (newId) {
    holders[newId].push_back(alias);
  }
}
