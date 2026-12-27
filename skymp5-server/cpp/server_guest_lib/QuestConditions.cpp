#include "QuestConditions.h"

#include "FormDesc.h"
#include "GlobalVariables.h"
#include "MpActor.h"
#include "QuestAliasFills.h"
#include "Quests.h"
#include "WorldState.h"
#include "libespm/Convert.h"
#include "libespm/FLST.h"
#include "libespm/RACE.h"
#include "script_classes/PapyrusFormList.h"
#include <algorithm>
#include <cstring>
#include <fmt/format.h>
#include <limits>
#include <map>

namespace {
// The condition functions, by the index the game gives them (xEdit's
// wbDefinitionsTES5 and the Creation Kit's list): those the log entries of
// the five masters use (measured 7 Dec 2026, Thornswood #8376) and those
// their aliases' Match Conditions use that the server answers (Thornswood
// #8375). Kept in espm::CTDA::Function with the perk entry points' ones.
using enum espm::CTDA::Function;

// The functions that ask about what the condition runs on. The rest ask
// about quests, globals and aliases, whatever it runs on.
bool AsksAboutSubject(uint16_t function)
{
  switch (function) {
    case kGetDisabled:
    case kGetDead:
    case kGetItemCount:
    case kGetInCell:
    case kGetInFaction:
    case kGetIsID:
    case kGetIsReference:
    case kHasSameEditorLocAsRef:
    case kHasSameEditorLocAsRefAlias:
    case kGetInCurrentLoc:
    case kIsChild:
    case kHasKeyword:
    case kHasRefType:
    case kLocationHasKeyword:
    case kLocationHasRefType:
    case kGetIsEditorLocation:
    case kGetIsAliasRef:
    case kGetIsEditorLocAlias:
    case kIsLinkedTo:
    case kGetDistance:
    case kGetLocked:
    case kGetLockLevel:
    case kGetLockIsBroken:
      return true;
    default:
      return false;
  }
}

// The CTDA type byte: the comparison in its top three bits, then the flags.
constexpr uint8_t kFlagOr = 0x01;
constexpr uint8_t kFlagUseAliases = 0x02;
constexpr uint8_t kFlagUseGlobal = 0x04;
constexpr uint8_t kFlagSwapSubjectAndTarget = 0x10;

// The player's own reference. A condition that names it asks about the
// person whose script set the stage or started the quest.
constexpr uint32_t kPlayerRefId = 0x14;

std::optional<float> ToFloat(const VarValue& value)
{
  switch (value.GetType()) {
    case VarValue::kType_Integer:
      return static_cast<float>(static_cast<int>(value));
    case VarValue::kType_Float:
      return static_cast<float>(static_cast<double>(value));
    case VarValue::kType_Bool:
      return static_cast<bool>(value) ? 1.f : 0.f;
    default:
      return std::nullopt;
  }
}

std::string Describe(const espm::CTDA& ctda)
{
  return fmt::format("{} ({:x}, {:x})",
                     QuestConditions::FunctionName(ctda.functionIndex),
                     ctda.GetDefaultData().firstParameter,
                     ctda.GetDefaultData().secondParameter);
}
}

QuestConditions::QuestConditions(Quests& quests_)
  : quests(quests_)
{
}

bool QuestConditions::IsKnownFunction(uint16_t functionIndex)
{
  switch (functionIndex) {
    case kGetDisabled:
    case kGetDead:
    case kGetItemCount:
    case kGetQuestRunning:
    case kGetStage:
    case kGetStageDone:
    case kGetInCell:
    case kGetInFaction:
    case kGetIsID:
    case kGetGlobalValue:
    case kGetDeadCount:
    case kGetIsReference:
    case kHasSameEditorLocAsRef:
    case kHasSameEditorLocAsRefAlias:
    case kGetInCurrentLoc:
    case kIsChild:
    case kGetQuestCompleted:
    case kHasKeyword:
    case kHasRefType:
    case kLocationHasKeyword:
    case kLocationHasRefType:
    case kGetIsEditorLocation:
    case kGetIsAliasRef:
    case kGetIsEditorLocAlias:
    case kLocAliasIsLocation:
    case kLocAliasHasKeyword:
    case kGetVMQuestVariable:
    case kIsLinkedTo:
    case kGetDistance:
    case kGetLocked:
    case kGetLockLevel:
    case kGetLockIsBroken:
      return true;
    default:
      return false;
  }
}

std::string QuestConditions::FunctionName(uint16_t functionIndex)
{
  // The functions the server answers, and the others the alias conditions
  // of the five masters use most (measured 7 Dec 2026), named for the log.
  static const std::map<uint16_t, const char*> kNames = {
    { kGetDistance, "GetDistance" },
    { kGetLocked, "GetLocked" },
    { 14, "GetActorValue" },
    { 18, "GetCurrentTime" },
    { kGetDisabled, "GetDisabled" },
    { kGetDead, "GetDead" },
    { kGetItemCount, "GetItemCount" },
    { kGetQuestRunning, "GetQuestRunning" },
    { kGetStage, "GetStage" },
    { kGetStageDone, "GetStageDone" },
    { kGetLockLevel, "GetLockLevel" },
    { kGetInCell, "GetInCell" },
    { 69, "GetIsRace" },
    { 70, "GetIsSex" },
    { kGetInFaction, "GetInFaction" },
    { kGetIsID, "GetIsID" },
    { kGetGlobalValue, "GetGlobalValue" },
    { kGetDeadCount, "GetDeadCount" },
    { 125, "IsGuard" },
    { kGetIsReference, "GetIsReference" },
    { 161, "GetIsCurrentPackage" },
    { kHasSameEditorLocAsRef, "HasSameEditorLocAsRef" },
    { kHasSameEditorLocAsRefAlias, "HasSameEditorLocAsRefAlias" },
    { 258, "HasAssociationType" },
    { 300, "IsInInterior" },
    { 353, "IsActor" },
    { 354, "IsEssential" },
    { kGetInCurrentLoc, "GetInCurrentLoc" },
    { 360, "GetInCurrentLocAlias" },
    { kIsChild, "IsChild" },
    { 403, "GetRelationshipRank" },
    { 426, "GetIsVoiceType" },
    { 444, "GetInCurrentLocFormList" },
    { 503, "GetAllowWorldInteractions" },
    { kGetLockIsBroken, "GetLockIsBroken" },
    { kGetQuestCompleted, "GetQuestCompleted" },
    { kHasKeyword, "HasKeyword" },
    { kHasRefType, "HasRefType" },
    { kLocationHasKeyword, "LocationHasKeyword" },
    { kLocationHasRefType, "LocationHasRefType" },
    { kGetIsEditorLocation, "GetIsEditorLocation" },
    { kGetIsAliasRef, "GetIsAliasRef" },
    { kGetIsEditorLocAlias, "GetIsEditorLocAlias" },
    { kLocAliasIsLocation, "LocAliasIsLocation" },
    { kLocAliasHasKeyword, "LocAliasHasKeyword" },
    { kGetVMQuestVariable, "GetVMQuestVariable" },
    { 641, "IsUnique" },
    { kIsLinkedTo, "IsLinkedTo" },
    { 651, "GetKeywordDataForCurrentLocation" },
  };
  auto it = kNames.find(functionIndex);
  return it == kNames.end()
    ? fmt::format("condition function {}", functionIndex)
    : fmt::format("{} ({})", it->second, functionIndex);
}

// The game's order: OR binds closer than AND. A condition with the OR flag
// is ORed with the one after it, and a run of them is one group; the groups
// are ANDed. A group holds when one of its conditions holds and fails when
// all of them fail; the conditions hold when every group holds and fail as
// soon as one group fails, whatever the server can't answer elsewhere.
QuestConditions::Answer QuestConditions::Evaluate(
  QuestGameObject& quest, const std::vector<espm::ConditionRecord>& conditions,
  Subject subject, MpActor* person)
{
  Answer result;
  Answer group{ Answer::Kind::kFails, "" };

  for (size_t i = 0; i < conditions.size(); ++i) {
    const auto& condition = conditions[i];
    if (group.kind != Answer::Kind::kHolds) {
      auto one = EvaluateOne(quest, condition, subject, person);
      if (one.kind == Answer::Kind::kHolds) {
        group = one;
      } else if (one.kind == Answer::Kind::kUnknown &&
                 group.kind == Answer::Kind::kFails) {
        group = one;
      }
    }

    const bool ored = (condition.ctda.operatorFlag & kFlagOr) != 0;
    if (ored && i + 1 < conditions.size()) {
      continue;
    }
    if (group.kind == Answer::Kind::kFails) {
      return group;
    }
    if (group.kind == Answer::Kind::kUnknown &&
        result.kind == Answer::Kind::kHolds) {
      result = group;
    }
    group = Answer{ Answer::Kind::kFails, "" };
  }
  return result;
}

QuestConditions::Answer QuestConditions::EvaluateOne(
  QuestGameObject& quest, const espm::ConditionRecord& condition,
  Subject subject, MpActor* person)
{
  const auto& ctda = condition.ctda;
  if (!IsKnownFunction(ctda.functionIndex)) {
    return { Answer::Kind::kUnknown,
             fmt::format("{} is not one the server answers", Describe(ctda)) };
  }
  if (ctda.operatorFlag & kFlagSwapSubjectAndTarget) {
    return { Answer::Kind::kUnknown,
             fmt::format("{} swaps its subject and target, and a quest has "
                         "no target",
                         Describe(ctda)) };
  }

  Subject runsOn;
  if (AsksAboutSubject(ctda.functionIndex)) {
    switch (ctda.runOnType) {
      case espm::CTDA::RunOnTypeFlags::Subject:
        if (!subject.id) {
          return { Answer::Kind::kUnknown,
                   fmt::format("{} asks about the person who set the "
                               "stage, and no person's script set it",
                               Describe(ctda)) };
        }
        runsOn = subject;
        break;
      case espm::CTDA::RunOnTypeFlags::Reference: {
        const uint32_t refId =
          quest.ToGlobalId(static_cast<uint32_t>(ctda.reference));
        if (refId != kPlayerRefId) {
          runsOn = { refId, false };
          break;
        }
        if (!person) {
          return { Answer::Kind::kUnknown,
                   fmt::format("{} asks about the player, and no person's "
                               "script set the stage or started the quest",
                               Describe(ctda)) };
        }
        runsOn = { person->GetFormId(), false };
        break;
      }
      case espm::CTDA::RunOnTypeFlags::QuestAlias: {
        // The alias is the CTDA's third parameter (xEdit: "Quest Alias").
        auto alias = quest.GetAlias(ctda.unknown2);
        if (!alias) {
          return { Answer::Kind::kUnknown,
                   fmt::format("{} runs on alias {}, which the quest does not "
                               "have",
                               Describe(ctda), ctda.unknown2) };
        }
        // A condition on an empty alias does not hold.
        if (!alias->GetFilledId()) {
          return { Answer::Kind::kFails, "" };
        }
        runsOn = { alias->GetFilledId(), alias->IsLocationAlias() };
        break;
      }
      default:
        return { Answer::Kind::kUnknown,
                 fmt::format("{} runs on {} (run on type {}), which a quest "
                             "does not have",
                             Describe(ctda),
                             ctda.runOnType ==
                                 espm::CTDA::RunOnTypeFlags::EventData
                               ? "its event's data"
                               : "its target",
                             static_cast<uint32_t>(ctda.runOnType)) };
    }
  }

  auto value = CallFunction(quest, condition, runsOn, person);
  if (!value.value) {
    return { Answer::Kind::kUnknown,
             fmt::format("{} {}", Describe(ctda), value.why) };
  }

  float comparison = ctda.comparisonValue;
  if (ctda.operatorFlag & kFlagUseGlobal) {
    uint32_t rawGlobal = 0;
    std::memcpy(&rawGlobal, &ctda.comparisonValue, sizeof(rawGlobal));
    const uint32_t globalId = quest.ToGlobalId(rawGlobal);
    auto global = quests.GetWorldState().GetGlobalVariables().Get(globalId);
    if (!global) {
      return { Answer::Kind::kUnknown,
               fmt::format("{} is compared with {:x}, which is not a global",
                           Describe(ctda), globalId) };
    }
    comparison = *global;
  }

  return { espm::CTDA::Compare(*value.value, ctda.GetOperator(), comparison)
             ? Answer::Kind::kHolds
             : Answer::Kind::kFails,
           "" };
}

QuestConditions::Value QuestConditions::CallFunction(
  QuestGameObject& quest, const espm::ConditionRecord& condition,
  Subject runsOn, MpActor* person)
{
  const auto& ctda = condition.ctda;
  const auto params = ctda.GetDefaultData();
  const auto formParam = [&](uint32_t raw) {
    return raw ? quest.ToGlobalId(raw) : 0;
  };
  auto& worldState = quests.GetWorldState();
  auto& world = quests.GetAliasWorld();
  auto& br = worldState.GetEspm().GetBrowser();
  auto& cache = worldState.GetEspmCache();

  const auto yes = [](bool b) { return Value{ b ? 1.f : 0.f, "" }; };
  const auto questParam = [&]() -> std::shared_ptr<QuestGameObject> {
    return quests.Get(formParam(params.firstParameter));
  };
  const auto notQuest = [&] {
    return Value{ std::nullopt,
                  fmt::format("names {:x}, which is not a quest",
                              formParam(params.firstParameter)) };
  };
  // The alias the first parameter names, of the kind the function wants.
  const auto aliasParam =
    [&](bool location) -> std::shared_ptr<AliasGameObject> {
    auto alias = quest.GetAlias(static_cast<int32_t>(params.firstParameter));
    return alias && alias->IsLocationAlias() == location ? alias : nullptr;
  };
  const auto notAlias = [&](bool location) {
    return Value{ std::nullopt,
                  fmt::format("names alias {}, which is not a {} alias of "
                              "the quest",
                              params.firstParameter,
                              location ? "location" : "reference") };
  };

  switch (ctda.functionIndex) {
    case kGetQuestRunning: {
      auto other = questParam();
      return other ? yes(other->IsRunning()) : notQuest();
    }
    case kGetStage: {
      auto other = questParam();
      return other ? Value{ static_cast<float>(other->GetCurrentStage()), "" }
                   : notQuest();
    }
    case kGetStageDone: {
      auto other = questParam();
      return other
        ? yes(other->IsStageDone(static_cast<int32_t>(params.secondParameter)))
        : notQuest();
    }
    case kGetQuestCompleted: {
      auto other = questParam();
      return other ? yes(other->IsCompleted()) : notQuest();
    }
    case kGetVMQuestVariable: {
      auto other = questParam();
      if (!other) {
        return notQuest();
      }
      const auto& name = condition.secondStringParameter;
      auto variable = other->GetScriptVariable(name);
      if (!variable) {
        return { std::nullopt,
                 fmt::format("reads '{}', which no script on {} the server "
                             "attached has",
                             name, other->GetStringID()) };
      }
      auto value = ToFloat(*variable);
      if (!value) {
        return { std::nullopt,
                 fmt::format("reads '{}', which is not a number", name) };
      }
      return { value, "" };
    }
    case kGetGlobalValue: {
      const uint32_t globalId = formParam(params.firstParameter);
      auto value = worldState.GetGlobalVariables().Get(globalId);
      if (!value) {
        return { std::nullopt,
                 fmt::format("names {:x}, which is not a global", globalId) };
      }
      return { value, "" };
    }
    case kGetDeadCount:
      return { static_cast<float>(worldState.CountDeadActorsOfBase(
                 formParam(params.firstParameter))),
               "" };
    case kLocAliasIsLocation:
    case kLocAliasHasKeyword: {
      auto alias = aliasParam(true);
      if (!alias) {
        return notAlias(true);
      }
      const uint32_t location = alias->GetFilledId();
      if (!location) {
        return yes(false);
      }
      const uint32_t wanted = formParam(params.secondParameter);
      if (ctda.functionIndex == kLocAliasIsLocation) {
        return yes(location == wanted);
      }
      return yes(world.LocationHasKeyword(location, wanted));
    }
    default:
      break;
  }

  // The functions about what the condition runs on.
  const uint32_t id = runsOn.id;
  if (runsOn.isLocation) {
    switch (ctda.functionIndex) {
      case kHasKeyword:
      case kLocationHasKeyword:
        return yes(
          world.LocationHasKeyword(id, formParam(params.firstParameter)));
      case kLocationHasRefType:
        return yes(
          world.LocationHasRefType(id, formParam(params.firstParameter)));
      default:
        // Asks about a reference, and a location is none.
        return yes(false);
    }
  }

  // Read from the plugins, whether or not the server has loaded the
  // reference.
  switch (ctda.functionIndex) {
    case kLocationHasKeyword:
    case kLocationHasRefType:
      // Asks about a location, and a reference is none.
      return yes(false);
    case kGetIsID:
      return yes(world.BaseOf(id) == formParam(params.firstParameter));
    case kGetIsReference:
      return yes(id == formParam(params.firstParameter));
    case kGetIsAliasRef: {
      auto alias = aliasParam(false);
      if (!alias) {
        return notAlias(false);
      }
      return yes(alias->GetFilledId() && alias->GetFilledId() == id);
    }
    // The editor location is the one given or one of its child locations
    // (the Creation Kit wiki: "is (or has a parent location of)").
    case kGetIsEditorLocation:
      return yes(world.IsOrIsIn(world.EditorLocationOf(id),
                                formParam(params.firstParameter)));
    case kGetIsEditorLocAlias: {
      auto alias = aliasParam(true);
      if (!alias) {
        return notAlias(true);
      }
      const uint32_t location = alias->GetFilledId();
      return yes(location &&
                 world.IsOrIsIn(world.EditorLocationOf(id), location));
    }
    case kHasSameEditorLocAsRef:
    case kHasSameEditorLocAsRefAlias: {
      uint32_t other = 0;
      if (ctda.functionIndex == kHasSameEditorLocAsRef) {
        other = formParam(params.firstParameter);
      } else {
        auto alias = aliasParam(false);
        if (!alias) {
          return notAlias(false);
        }
        other = alias->GetFilledId();
      }
      if (!other) {
        return yes(false);
      }
      // Both editor locations, each taken up to its first location with the
      // keyword (any location for none).
      const uint32_t keyword = formParam(params.secondParameter);
      const uint32_t mine =
        world.LocationOrParentWithKeyword(world.EditorLocationOf(id), keyword);
      return yes(mine &&
                 mine ==
                   world.LocationOrParentWithKeyword(
                     world.EditorLocationOf(other), keyword));
    }
    case kHasKeyword: {
      auto keywords = world.BaseKeywordsOf(id);
      return yes(std::find(keywords.begin(), keywords.end(),
                           formParam(params.firstParameter)) !=
                 keywords.end());
    }
    case kHasRefType:
      return yes(world.RefHasRefType(id, formParam(params.firstParameter)));
    case kIsLinkedTo:
      return yes(world.IsLinkedTo(id, formParam(params.firstParameter),
                                  formParam(params.secondParameter)));
    case kGetInCell:
      return yes(world.CurrentCellOf(id) == formParam(params.firstParameter));
    case kGetInCurrentLoc:
      return yes(world.IsOrIsIn(world.CurrentLocationOf(id),
                                formParam(params.firstParameter)));
    default:
      break;
  }

  // The server's own state of the reference.
  auto& form = worldState.LookupFormById(id);
  auto refr = dynamic_cast<MpObjectReference*>(form.get());
  if (!refr) {
    return { std::nullopt,
             fmt::format("runs on {:x}, which is not a reference on the "
                         "server",
                         id) };
  }
  MpActor* actor = refr->AsActor();

  switch (ctda.functionIndex) {
    case kGetDisabled:
      return yes(refr->IsDisabled());
    case kGetDead:
      return yes(actor && actor->IsDead());
    case kGetItemCount: {
      const uint32_t itemId = formParam(params.firstParameter);
      auto& inventory = refr->GetInventory();
      auto lookup = br.LookupById(itemId);
      if (espm::Convert<espm::FLST>(lookup.rec)) {
        // A form list counts every item on it, what scripts added included
        // (Thornswood #10115).
        uint32_t count = 0;
        for (auto formId :
             PapyrusFormList::GetForms(lookup, refr->GetParent())) {
          count += inventory.GetItemCount(formId);
        }
        return { static_cast<float>(count), "" };
      }
      return { static_cast<float>(inventory.GetItemCount(itemId)), "" };
    }
    case kGetInFaction:
      return yes(actor &&
                 actor->IsInFaction(FormDesc::FromFormId(
                   formParam(params.firstParameter), worldState.espmFiles)));
    case kIsChild: {
      if (!actor) {
        return yes(false);
      }
      auto race =
        espm::Convert<espm::RACE>(br.LookupById(actor->GetRaceId()).rec);
      return yes(race &&
                 (race->GetData(cache).flags & espm::RACE::Flags::kChild));
    }
    // THORNSWOOD (Thornswood #9672). A lock as the server keeps it, and how
    // far the reference stands from another: Odin's Latch Crack finds the
    // locks it lowers with these (locked, level 100 or lower, not broken,
    // nearer than 640 to its caster). The server breaks no lock (the game
    // breaks one only when a script asks it to), so none is broken.
    case kGetLocked:
      return yes(refr->IsLocked());
    case kGetLockLevel:
      return { static_cast<float>(refr->HasLock() ? refr->GetLockLevel() : 0),
               "" };
    case kGetLockIsBroken:
      return yes(false);
    case kGetDistance: {
      // The other reference is the first parameter: an alias of the quest
      // when the condition says it names aliases, else a reference, the
      // player's own being the person the quest starts for.
      uint32_t otherId = 0;
      if (ctda.operatorFlag & kFlagUseAliases) {
        auto alias = aliasParam(false);
        if (!alias) {
          return notAlias(false);
        }
        otherId = alias->GetFilledId();
        if (!otherId) {
          return { std::nullopt,
                   fmt::format("names alias {}, which is empty",
                               params.firstParameter) };
        }
      } else {
        otherId = formParam(params.firstParameter);
        if (otherId == kPlayerRefId) {
          if (!person) {
            return { std::nullopt,
                     "names the player, and the quest starts for nobody" };
          }
          otherId = person->GetFormId();
        }
      }
      auto other = dynamic_cast<MpObjectReference*>(
        worldState.LookupFormById(otherId).get());
      if (!other) {
        return { std::nullopt,
                 fmt::format("names {:x}, which is not a reference on the "
                             "server",
                             otherId) };
      }
      // Apart in different cells or worlds, as the game has them.
      if (other->GetCellOrWorld() != refr->GetCellOrWorld()) {
        return { std::numeric_limits<float>::max(), "" };
      }
      return { (other->GetPos() - refr->GetPos()).Length(), "" };
    }
    default:
      return { std::nullopt, "is not one the server answers" };
  }
}
