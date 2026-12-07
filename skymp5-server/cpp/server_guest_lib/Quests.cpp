#include "Quests.h"

#include "MpActor.h"
#include "MpChangeForms.h"
#include "ScriptVariablesHolder.h"
#include "WorldState.h"
#include "libespm/ACHR.h"
#include "libespm/Convert.h"
#include "papyrus-vm/Utils.h"
#include <algorithm>
#include <fmt/format.h>
#include <fmt/ranges.h>
#include <spdlog/spdlog.h>

namespace {
// The player's own reference in Skyrim.esm. An alias forced to it is the
// single player's, and on the server nobody is that one person.
constexpr uint32_t kQuestsPlayerRefId = 0x14;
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
  return (record.flags & espm::QUST::Alias::Optional) != 0;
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

std::optional<std::string> QuestGameObject::Fill(AliasGameObject& alias)
{
  const auto& r = alias.GetRecord();
  auto& br = quests.GetWorldState().GetEspm().GetBrowser();

  if (alias.IsLocationAlias()) {
    if (r.aliasForcedLocation) {
      const uint32_t id = record.ToGlobalId(r.aliasForcedLocation);
      auto lookup = br.LookupById(id);
      if (!lookup.rec || lookup.rec->GetType() != "LCTN") {
        return fmt::format("is forced to {:x}, which is not a location", id);
      }
      alias.SetFilled(id);
      return std::nullopt;
    }
  } else if (r.aliasForcedReference) {
    const uint32_t id = record.ToGlobalId(r.aliasForcedReference);
    if (id == kQuestsPlayerRefId) {
      return "is forced to the player's own reference, and nobody is that "
             "one person on the server";
    }
    auto lookup = br.LookupById(id);
    if (!lookup.rec ||
        (lookup.rec->GetType() != "REFR" && lookup.rec->GetType() != "ACHR")) {
      return fmt::format("is forced to {:x}, which is not a placed reference",
                         id);
    }
    alias.SetFilled(id);
    return std::nullopt;
  } else if (r.aliasUniqueActor) {
    const uint32_t baseId = record.ToGlobalId(r.aliasUniqueActor);
    const uint32_t refId = quests.FindUniqueActorReference(baseId);
    if (!refId) {
      return fmt::format("is the unique actor {:x}, who has no placed "
                         "reference",
                         baseId);
    }
    alias.SetFilled(refId);
    return std::nullopt;
  }

  if (r.aliasCreatedObject) {
    return "is filled by creating an object, which the server can't do yet";
  }
  if (r.externalAliasReference) {
    return "is filled from another quest's alias, which the server can't do "
           "yet";
  }
  if (r.referenceAliasLocation || r.locationAliasReference) {
    return "is filled from another alias's location or reference, which the "
           "server can't do yet";
  }
  if (r.fromEvent) {
    return "is filled from the event that starts the quest, which the server "
           "can't do yet";
  }
  if (r.nearAlias) {
    return "is filled by what is near another alias, which the server can't "
           "do yet";
  }
  return "is filled by its conditions, which the server can't do yet";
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
      spdlog::warn("{}: script '{}' not found in the script storage",
                   GetStringID(), missing);
      continue;
    }
    infos.push_back(
      { script.scriptName,
        std::make_shared<ScriptVariablesHolder>(
          script.scriptName, record, espm::LookupResult(),
          &worldState.GetEspm().GetBrowser(), &cache, &worldState) });
  }
  vm.AddObject(self.lock(), infos);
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
        spdlog::warn("{}: script '{}' not found in the script storage",
                     alias.GetStringID(), missing);
        continue;
      }
      infos.push_back({ script.scriptName,
                        std::make_shared<ScriptVariablesHolder>(
                          script, record, &worldState.GetEspm().GetBrowser(),
                          &cache, &worldState) });
    }
    vm.AddObject(GetAlias(alias.GetId()), infos);
  }
}

bool QuestGameObject::Start(MpActor* startedBy)
{
  if (running) {
    Resume();
    return true;
  }

  for (auto& alias : aliases) {
    auto whyNot = Fill(*alias);
    if (!whyNot) {
      continue;
    }
    if (alias->IsOptional()) {
      spdlog::debug("{}: optional {} is left empty, it {}", GetStringID(),
                    alias->GetStringID(), *whyNot);
      continue;
    }
    spdlog::info("{} did not start: its required {} {}", GetStringID(),
                 alias->GetStringID(), *whyNot);
    for (auto& filled : aliases) {
      filled->SetFilled(0);
    }
    return false;
  }

  running = true;
  Save();

  const bool firstStart = !scriptsAttached;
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
  if (firstStart) {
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
  quests.SendEvent(selfPtr, "OnInit", {}, nullptr);
  for (auto& alias : aliases) {
    if (!alias->scripts.empty()) {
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
        alias->GetId(),
        FormDesc::FromFormId(alias->GetFilledId(), espmFiles));
    }
  }
  std::sort(state.aliasFills.begin(), state.aliasFills.end(),
            [](auto& a, auto& b) { return a.first < b.first; });
  return state;
}

void QuestGameObject::ApplySaved(const QuestState& state)
{
  const auto& espmFiles = quests.GetWorldState().espmFiles;
  running = state.running;
  completed = state.completed;
  currentStage = state.currentStage;
  stagesDone = std::set<int32_t>(state.stagesDone.begin(),
                                state.stagesDone.end());
  resumePending = running;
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
  for (auto& alias : aliases) {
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
  Save();
  if (wasRunning) {
    Start(nullptr);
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

  // The game picks the first log entry whose conditions hold; the server
  // can't test a log entry's conditions yet, so it takes the first.
  constexpr int32_t kLogIndex = 0;
  RunFragment(stage, kLogIndex, setBy);

  if (!found->logEntries.empty() &&
      (found->logEntries.front().logFlags &
       espm::QUST::QuestStage::QuestLogEntry::CompleteQuest)) {
    CompleteQuest();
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
{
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

void Quests::Save(const QuestGameObject& quest)
{
  MpChangeForm changeForm;
  changeForm.recType = MpChangeForm::QUST;
  changeForm.formDesc =
    FormDesc::FromFormId(quest.GetFormId(), worldState.espmFiles);
  changeForm.baseDesc = changeForm.formDesc;
  changeForm.quest = quest.GetState();
  worldState.RequestQuestSave(std::move(changeForm));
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
               "quests that start with the game started on the server",
               resumed, saved, started, startGameEnabled);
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
  UnregisterForUpdate(object.get());
  uint32_t timerId = 0;
  auto promise = worldState.SetTimer(
    std::chrono::milliseconds(static_cast<int64_t>(seconds * 1000.0)),
    &timerId);
  updateTimers[object.get()] = timerId;
  std::weak_ptr<IGameObject> weak = object;
  promise.Then([this, weak, timerId](const Viet::Void&) {
    auto object = weak.lock();
    if (!object) {
      return;
    }
    auto it = updateTimers.find(object.get());
    if (it == updateTimers.end() || it->second != timerId) {
      return;
    }
    updateTimers.erase(it);
    SendEvent(object, "OnUpdate", {}, nullptr);
  });
}

void Quests::UnregisterForUpdate(IGameObject* object)
{
  auto it = updateTimers.find(object);
  if (it != updateTimers.end()) {
    worldState.RemoveTimer(it->second);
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
