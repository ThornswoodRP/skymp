#include "QuestConditions.h"

#include "GlobalVariables.h"
#include "MpActor.h"
#include "Quests.h"
#include "WorldState.h"
#include "libespm/CELL.h"
#include "libespm/Convert.h"
#include "libespm/FLST.h"
#include "libespm/GroupUtils.h"
#include "libespm/LCTN.h"
#include "libespm/RACE.h"
#include "libespm/REFR.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <fmt/format.h>
#include <set>

namespace {
// The condition functions, by the index the game gives them (xEdit's
// wbDefinitionsTES5 and the Creation Kit's list).
enum Function : uint16_t
{
  kGetDisabled = 35,
  kGetDead = 46,
  kGetItemCount = 47,
  kGetQuestRunning = 56,
  kGetStage = 58,
  kGetStageDone = 59,
  kGetInCell = 67,
  kGetInFaction = 71,
  kGetGlobalValue = 74,
  kGetDeadCount = 84,
  kGetInCurrentLoc = 359,
  kIsChild = 365,
  kGetQuestCompleted = 543,
  kGetIsEditorLocation = 565,
  kGetIsAliasRef = 566,
  kLocAliasIsLocation = 605,
  kLocAliasHasKeyword = 610,
  kGetVMQuestVariable = 629
};

// The functions that ask about the reference the condition runs on. The
// rest ask about quests, globals and aliases, whatever it runs on.
bool AsksAboutReference(uint16_t function)
{
  switch (function) {
    case kGetDisabled:
    case kGetDead:
    case kGetItemCount:
    case kGetInCell:
    case kGetInFaction:
    case kGetInCurrentLoc:
    case kIsChild:
    case kGetIsEditorLocation:
    case kGetIsAliasRef:
      return true;
    default:
      return false;
  }
}

// The CTDA type byte: the comparison in its top three bits, then the flags.
constexpr uint8_t kFlagOr = 0x01;
constexpr uint8_t kFlagUseGlobal = 0x04;

// The player's own reference. A condition that runs on it asks about the
// person whose script set the stage.
constexpr uint32_t kPlayerRefId = 0x14;

// Exterior cells are 4096 units on a side.
constexpr float kCellSize = 4096.f;

bool Compare(float a, espm::CTDA::Operator op, float b)
{
  switch (op) {
    case espm::CTDA::Operator::EqualTo:
      return a == b;
    case espm::CTDA::Operator::NotEqualTo:
      return a != b;
    case espm::CTDA::Operator::GreaterThen:
      return a > b;
    case espm::CTDA::Operator::GreaterThenOrEqualTo:
      return a >= b;
    case espm::CTDA::Operator::LessThen:
      return a < b;
    case espm::CTDA::Operator::LessThenOrEqualTo:
      return a <= b;
  }
  return false;
}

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
  return fmt::format("condition function {} ({:x}, {:x})", ctda.functionIndex,
                     ctda.GetDefaultData().firstParameter,
                     ctda.GetDefaultData().secondParameter);
}
}

QuestConditions::QuestConditions(WorldState& worldState_)
  : worldState(worldState_)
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
    case kGetGlobalValue:
    case kGetDeadCount:
    case kGetInCurrentLoc:
    case kIsChild:
    case kGetQuestCompleted:
    case kGetIsEditorLocation:
    case kGetIsAliasRef:
    case kLocAliasIsLocation:
    case kLocAliasHasKeyword:
    case kGetVMQuestVariable:
      return true;
    default:
      return false;
  }
}

// The game's order: OR binds closer than AND. A condition with the OR flag
// is ORed with the one after it, and a run of them is one group; the groups
// are ANDed. A group holds when one of its conditions holds and fails when
// all of them fail; the conditions hold when every group holds and fail as
// soon as one group fails, whatever the server can't answer elsewhere.
QuestConditions::Answer QuestConditions::Evaluate(
  QuestGameObject& quest, const std::vector<espm::ConditionRecord>& conditions,
  MpActor* subject)
{
  Answer result;
  Answer group{ Answer::Kind::kFails, "" };

  for (size_t i = 0; i < conditions.size(); ++i) {
    const auto& condition = conditions[i];
    if (group.kind != Answer::Kind::kHolds) {
      auto one = EvaluateOne(quest, condition, subject);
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
  MpActor* subject)
{
  const auto& ctda = condition.ctda;
  if (!IsKnownFunction(ctda.functionIndex)) {
    return { Answer::Kind::kUnknown,
             fmt::format("{} is not one the server answers",
                         Describe(ctda)) };
  }

  MpObjectReference* runsOn = nullptr;
  if (AsksAboutReference(ctda.functionIndex)) {
    const auto noPerson = [&] {
      return Answer{ Answer::Kind::kUnknown,
                     fmt::format("{} asks about the person who set the "
                                 "stage, and no person's script set it",
                                 Describe(ctda)) };
    };
    switch (ctda.runOnType) {
      case espm::CTDA::RunOnTypeFlags::Subject:
      case espm::CTDA::RunOnTypeFlags::Target:
        if (!subject) {
          return noPerson();
        }
        runsOn = subject;
        break;
      case espm::CTDA::RunOnTypeFlags::Reference: {
        const uint32_t refId =
          quest.ToGlobalId(static_cast<uint32_t>(ctda.reference));
        if (refId == kPlayerRefId) {
          if (!subject) {
            return noPerson();
          }
          runsOn = subject;
          break;
        }
        auto& form = worldState.LookupFormById(refId);
        runsOn = form ? dynamic_cast<MpObjectReference*>(form.get()) : nullptr;
        if (!runsOn) {
          return { Answer::Kind::kUnknown,
                   fmt::format("{} runs on {:x}, which is not a reference on "
                               "the server",
                               Describe(ctda), refId) };
        }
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
        auto& form = worldState.LookupFormById(alias->GetFilledId());
        runsOn = form ? dynamic_cast<MpObjectReference*>(form.get()) : nullptr;
        if (!runsOn) {
          return { Answer::Kind::kUnknown,
                   fmt::format("{} runs on alias {}, whose {:x} is not a "
                               "reference on the server",
                               Describe(ctda), ctda.unknown2,
                               alias->GetFilledId()) };
        }
        break;
      }
      default:
        return { Answer::Kind::kUnknown,
                 fmt::format("{} runs on {}, which a quest stage does not "
                             "have",
                             Describe(ctda),
                             static_cast<uint32_t>(ctda.runOnType)) };
    }
  }

  auto value = CallFunction(quest, condition, runsOn);
  if (!value.value) {
    return { Answer::Kind::kUnknown,
             fmt::format("{} {}", Describe(ctda), value.why) };
  }

  float comparison = ctda.comparisonValue;
  if (ctda.operatorFlag & kFlagUseGlobal) {
    uint32_t rawGlobal = 0;
    std::memcpy(&rawGlobal, &ctda.comparisonValue, sizeof(rawGlobal));
    const uint32_t globalId = quest.ToGlobalId(rawGlobal);
    auto global = worldState.GetGlobalVariables().Get(globalId);
    if (!global) {
      return { Answer::Kind::kUnknown,
               fmt::format("{} is compared with {:x}, which is not a global",
                           Describe(ctda), globalId) };
    }
    comparison = *global;
  }

  return { Compare(*value.value, ctda.GetOperator(), comparison)
             ? Answer::Kind::kHolds
             : Answer::Kind::kFails,
           "" };
}

QuestConditions::Value QuestConditions::CallFunction(
  QuestGameObject& quest, const espm::ConditionRecord& condition,
  MpObjectReference* runsOn)
{
  const auto& ctda = condition.ctda;
  const auto params = ctda.GetDefaultData();
  const auto formParam = [&](uint32_t raw) { return quest.ToGlobalId(raw); };
  auto& quests = quest.GetQuests();
  auto& br = worldState.GetEspm().GetBrowser();
  auto& cache = worldState.GetEspmCache();

  const auto questParam = [&]() -> std::shared_ptr<QuestGameObject> {
    return quests.Get(formParam(params.firstParameter));
  };
  const auto notQuest = [&] {
    return Value{ std::nullopt,
                  fmt::format("names {:x}, which is not a quest",
                              formParam(params.firstParameter)) };
  };
  const auto yes = [](bool b) { return Value{ b ? 1.f : 0.f, "" }; };

  switch (ctda.functionIndex) {
    case kGetQuestRunning: {
      auto other = questParam();
      return other ? yes(other->IsRunning()) : notQuest();
    }
    case kGetStage: {
      auto other = questParam();
      return other
        ? Value{ static_cast<float>(other->GetCurrentStage()), "" }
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
      auto alias = quest.GetAlias(static_cast<int32_t>(params.firstParameter));
      if (!alias || !alias->IsLocationAlias()) {
        return { std::nullopt,
                 fmt::format("names alias {}, which is not a location alias "
                             "of the quest",
                             params.firstParameter) };
      }
      const uint32_t location = alias->GetFilledId();
      if (!location) {
        return yes(false);
      }
      const uint32_t wanted = formParam(params.secondParameter);
      if (ctda.functionIndex == kLocAliasIsLocation) {
        return yes(location == wanted);
      }
      auto keywords = br.LookupById(location).GetGlobalKeywordIds(cache);
      return yes(std::find(keywords.begin(), keywords.end(), wanted) !=
                 keywords.end());
    }
    default:
      break;
  }

  if (!runsOn) {
    return { std::nullopt, "has no reference to run on" };
  }
  MpActor* actor = runsOn->AsActor();

  switch (ctda.functionIndex) {
    case kGetDisabled:
      return yes(runsOn->IsDisabled());
    case kGetDead:
      return yes(actor && actor->IsDead());
    case kGetItemCount: {
      const uint32_t itemId = formParam(params.firstParameter);
      auto& inventory = runsOn->GetInventory();
      auto lookup = br.LookupById(itemId);
      if (auto list = espm::Convert<espm::FLST>(lookup.rec)) {
        // A form list counts every item on it.
        uint32_t count = 0;
        for (auto raw : list->GetData(cache).formIds) {
          count += inventory.GetItemCount(lookup.ToGlobalId(raw));
        }
        return { static_cast<float>(count), "" };
      }
      return { static_cast<float>(inventory.GetItemCount(itemId)), "" };
    }
    case kGetInCell:
      return yes(CurrentCell(*runsOn) == formParam(params.firstParameter));
    case kGetInFaction: {
      if (!actor) {
        return yes(false);
      }
      const auto faction = FormDesc::FromFormId(
        formParam(params.firstParameter), worldState.espmFiles);
      // A member is in a faction at rank 0 and up; -1 is not a member.
      for (auto& membership : actor->GetFactions(0, 127)) {
        if (membership.formDesc == faction) {
          return yes(true);
        }
      }
      return yes(false);
    }
    case kGetInCurrentLoc:
      return yes(IsOrIsIn(CurrentLocation(*runsOn),
                          formParam(params.firstParameter)));
    case kGetIsEditorLocation:
      return yes(IsOrIsIn(EditorLocation(*runsOn),
                          formParam(params.firstParameter)));
    case kIsChild: {
      if (!actor) {
        return yes(false);
      }
      auto race = espm::Convert<espm::RACE>(br.LookupById(actor->GetRaceId()).rec);
      return yes(race &&
                 (race->GetData(cache).flags & espm::RACE::Flags::kChild));
    }
    case kGetIsAliasRef: {
      auto alias = quest.GetAlias(static_cast<int32_t>(params.firstParameter));
      if (!alias || alias->IsLocationAlias()) {
        return { std::nullopt,
                 fmt::format("names alias {}, which is not a reference alias "
                             "of the quest",
                             params.firstParameter) };
      }
      return yes(alias->GetFilledId() &&
                 alias->GetFilledId() == runsOn->GetFormId());
    }
    default:
      return { std::nullopt, "is not one the server answers" };
  }
}

uint32_t QuestConditions::ExteriorCell(uint32_t worldId, float x, float y)
{
  if (!exteriorCells) {
    exteriorCells.emplace();
    auto& br = worldState.GetEspm().GetBrowser();
    auto& cache = worldState.GetEspmCache();
    for (auto& lookup : br.GetDistinctRecordsByType(espm::CELL::kType)) {
      auto cell = espm::Convert<espm::CELL>(lookup.rec);
      if (!cell) {
        continue;
      }
      const auto data = cell->GetData(cache);
      if ((data.flags & espm::CELL::Interior) || !data.hasGrid) {
        continue;
      }
      uint32_t rawWorld = 0;
      auto group = espm::GetExteriorWorldGroup(br, lookup.rec);
      if (!group || !group->GetParentWRLD(rawWorld)) {
        continue;
      }
      (*exteriorCells)[{ lookup.ToGlobalId(rawWorld), data.gridX,
                         data.gridY }] = lookup.ToGlobalId(cell->GetId());
    }
  }
  const auto gridX = static_cast<int32_t>(std::floor(x / kCellSize));
  const auto gridY = static_cast<int32_t>(std::floor(y / kCellSize));
  auto it = exteriorCells->find({ worldId, gridX, gridY });
  return it == exteriorCells->end() ? 0 : it->second;
}

uint32_t QuestConditions::CurrentCell(MpObjectReference& ref)
{
  const uint32_t cellOrWorld = ref.GetCellOrWorld().ToFormId(worldState.espmFiles);
  auto lookup = worldState.GetEspm().GetBrowser().LookupById(cellOrWorld);
  if (!lookup.rec) {
    return 0;
  }
  if (lookup.rec->GetType() == espm::CELL::kType) {
    return cellOrWorld;
  }
  const auto& pos = ref.GetPos();
  return ExteriorCell(cellOrWorld, pos.x, pos.y);
}

uint32_t QuestConditions::CellLocation(uint32_t cellId)
{
  auto lookup = worldState.GetEspm().GetBrowser().LookupById(cellId);
  auto cell = espm::Convert<espm::CELL>(lookup.rec);
  if (!cell) {
    return 0;
  }
  const uint32_t raw = cell->GetData(worldState.GetEspmCache()).locationId;
  return raw ? lookup.ToGlobalId(raw) : 0;
}

uint32_t QuestConditions::CurrentLocation(MpObjectReference& ref)
{
  return CellLocation(CurrentCell(ref));
}

// A reference's editor location is its own persistent location, else the
// location of the cell its plugin places it in. A form the server made has
// none.
uint32_t QuestConditions::EditorLocation(MpObjectReference& ref)
{
  auto& br = worldState.GetEspm().GetBrowser();
  auto& cache = worldState.GetEspmCache();
  auto lookup = br.LookupById(ref.GetFormId());
  if (!lookup.rec ||
      (lookup.rec->GetType() != "REFR" && lookup.rec->GetType() != "ACHR")) {
    return 0;
  }
  const auto data =
    reinterpret_cast<const espm::REFR*>(lookup.rec)->GetData(cache);
  if (data.persistentLocationId) {
    return lookup.ToGlobalId(data.persistentLocationId);
  }
  const uint32_t rawCellOrWorld = espm::GetWorldOrCell(br, lookup.rec);
  if (!rawCellOrWorld) {
    return 0;
  }
  const uint32_t cellOrWorld = lookup.ToGlobalId(rawCellOrWorld);
  auto parent = br.LookupById(cellOrWorld);
  if (parent.rec && parent.rec->GetType() == espm::CELL::kType) {
    return CellLocation(cellOrWorld);
  }
  if (!data.loc) {
    return 0;
  }
  return CellLocation(
    ExteriorCell(cellOrWorld, data.loc->pos[0], data.loc->pos[1]));
}

bool QuestConditions::IsOrIsIn(uint32_t location, uint32_t ancestor)
{
  auto& br = worldState.GetEspm().GetBrowser();
  auto& cache = worldState.GetEspmCache();
  // The parents of a location, until one is the ancestor or the chain ends
  // (or comes back on itself, which a plugin could make).
  std::set<uint32_t> seen;
  while (location && seen.insert(location).second) {
    if (location == ancestor) {
      return true;
    }
    auto lookup = br.LookupById(location);
    auto lctn = espm::Convert<espm::LCTN>(lookup.rec);
    if (!lctn) {
      return false;
    }
    const uint32_t rawParent = lctn->GetData(cache).parentLocationId;
    location = rawParent ? lookup.ToGlobalId(rawParent) : 0;
  }
  return false;
}
