#include "QuestAliasFills.h"

#include "FormDesc.h"
#include "LocationalDataUtils.h"
#include "MpActor.h"
#include "MpObjectReference.h"
#include "NiPoint3.h"
#include "Quests.h"
#include "WorldState.h"
#include "libespm/CELL.h"
#include "libespm/Convert.h"
#include "libespm/GroupUtils.h"
#include "libespm/LCTN.h"
#include "libespm/REFR.h"
#include "libespm/Utils.h"
#include <algorithm>
#include <cmath>
#include <fmt/format.h>

namespace {
// The record flags of a placed reference and of a cell this file reads.
constexpr uint32_t kQuestAliasPersistentFlag = 0x400;
constexpr uint32_t kQuestAliasCellInterior = 0x1;
constexpr float kQuestAliasCellSize = 4096.f;

const espm::REFR* QuestAliasAsRefr(const espm::LookupResult& lookup)
{
  if (!lookup.rec) {
    return nullptr;
  }
  auto type = lookup.rec->GetType();
  if (type != "REFR" && type != "ACHR") {
    return nullptr;
  }
  return reinterpret_cast<const espm::REFR*>(lookup.rec);
}
}

QuestAliasWorld::QuestAliasWorld(WorldState& worldState_)
  : worldState(worldState_)
{
}

const QuestAliasWorld::LocationData& QuestAliasWorld::Location(
  uint32_t locationId)
{
  auto it = locations.find(locationId);
  if (it != locations.end()) {
    return it->second;
  }
  LocationData data;
  auto lookup = worldState.GetEspm().GetBrowser().LookupById(locationId);
  if (auto lctn = espm::Convert<espm::LCTN>(lookup.rec)) {
    auto raw = lctn->GetData(worldState.GetEspmCache());
    data.parent =
      raw.parentLocationId ? lookup.ToGlobalId(raw.parentLocationId) : 0;
    for (auto keyword : raw.keywordIds) {
      data.keywords.push_back(lookup.ToGlobalId(keyword));
    }
    for (auto& ref : raw.staticRefs) {
      data.typedRefs.emplace_back(lookup.ToGlobalId(ref.locationRefTypeId),
                                  lookup.ToGlobalId(ref.refId));
    }
  }
  return locations.emplace(locationId, std::move(data)).first->second;
}

uint32_t QuestAliasWorld::ParentLocationOf(uint32_t locationId)
{
  return Location(locationId).parent;
}

bool QuestAliasWorld::LocationHasKeyword(uint32_t locationId,
                                         uint32_t keywordId)
{
  const auto& keywords = Location(locationId).keywords;
  return std::find(keywords.begin(), keywords.end(), keywordId) !=
    keywords.end();
}

uint32_t QuestAliasWorld::LocationOrParentWithKeyword(uint32_t locationId,
                                                      uint32_t keywordId)
{
  // A location's parents end at a top location; the count stops a record
  // whose parents name each other.
  for (int i = 0; locationId && i < 64; ++i) {
    if (!keywordId || LocationHasKeyword(locationId, keywordId)) {
      return locationId;
    }
    locationId = ParentLocationOf(locationId);
  }
  return 0;
}

bool QuestAliasWorld::LocationHasRefType(uint32_t locationId,
                                         uint32_t refTypeId)
{
  for (auto& [type, ref] : Location(locationId).typedRefs) {
    if (type == refTypeId) {
      return true;
    }
  }
  return false;
}

std::vector<uint32_t> QuestAliasWorld::RefsOfTypeIn(uint32_t locationId,
                                                    uint32_t refTypeId)
{
  std::vector<uint32_t> res;
  for (auto& [type, ref] : Location(locationId).typedRefs) {
    if (type == refTypeId &&
        std::find(res.begin(), res.end(), ref) == res.end()) {
      res.push_back(ref);
    }
  }
  IndexRefs();
  auto it = refsOfType.find(refTypeId);
  if (it != refsOfType.end()) {
    for (auto ref : it->second) {
      if (std::find(res.begin(), res.end(), ref) == res.end() &&
          EditorLocationOf(ref) == locationId) {
        res.push_back(ref);
      }
    }
  }
  return res;
}

bool QuestAliasWorld::RefHasRefType(uint32_t refId, uint32_t refTypeId)
{
  IndexRefs();
  auto it = refTypesOfRef.find(refId);
  if (it == refTypesOfRef.end()) {
    return false;
  }
  return std::find(it->second.begin(), it->second.end(), refTypeId) !=
    it->second.end();
}

const std::vector<uint32_t>& QuestAliasWorld::LinkedRefChildren(uint32_t refId)
{
  IndexRefs();
  auto it = linkChildren.find(refId);
  return it == linkChildren.end() ? noRefs : it->second;
}

bool QuestAliasWorld::IsLinkedTo(uint32_t refId, uint32_t targetId,
                                 uint32_t keywordId)
{
  auto lookup = worldState.GetEspm().GetBrowser().LookupById(refId);
  auto refr = QuestAliasAsRefr(lookup);
  if (!refr) {
    return false;
  }
  auto data = refr->GetData(worldState.GetEspmCache());
  for (auto& [keyword, target] : data.linkedRefs) {
    if (lookup.ToGlobalId(target) == targetId &&
        (!keywordId || lookup.ToGlobalId(keyword) == keywordId)) {
      return true;
    }
  }
  return false;
}

const std::vector<uint32_t>& QuestAliasWorld::PersistentRefs()
{
  IndexRefs();
  return persistentRefs;
}

const std::vector<uint32_t>& QuestAliasWorld::Locations()
{
  if (!locationIds) {
    locationIds.emplace();
    for (auto& lookup :
         worldState.GetEspm().GetBrowser().GetDistinctRecordsByType(
           espm::LCTN::kType)) {
      locationIds->push_back(lookup.ToGlobalId(lookup.rec->GetId()));
    }
    std::sort(locationIds->begin(), locationIds->end());
  }
  return *locationIds;
}

void QuestAliasWorld::IndexRefs()
{
  if (refsIndexed) {
    return;
  }
  refsIndexed = true;
  auto& cache = worldState.GetEspmCache();
  for (auto& lookup :
       worldState.GetEspm().GetBrowser().GetDistinctRecordsByType("REFR")) {
    auto refr = QuestAliasAsRefr(lookup);
    if (!refr) {
      continue;
    }
    const uint32_t id = lookup.ToGlobalId(lookup.rec->GetId());
    if (lookup.rec->GetFlags() & kQuestAliasPersistentFlag) {
      persistentRefs.push_back(id);
    }
    auto data = refr->GetData(cache);
    for (auto type : data.locationRefTypeIds) {
      const uint32_t globalType = lookup.ToGlobalId(type);
      refsOfType[globalType].push_back(id);
      refTypesOfRef[id].push_back(globalType);
    }
    for (auto& [keyword, target] : data.linkedRefs) {
      linkChildren[lookup.ToGlobalId(target)].push_back(id);
    }
  }
  for (auto locationId : Locations()) {
    for (auto& [type, ref] : Location(locationId).typedRefs) {
      refTypesOfRef[ref].push_back(type);
    }
  }
  std::sort(persistentRefs.begin(), persistentRefs.end());
  for (auto& [type, refs] : refsOfType) {
    std::sort(refs.begin(), refs.end());
  }
  for (auto& [target, refs] : linkChildren) {
    std::sort(refs.begin(), refs.end());
  }
}

void QuestAliasWorld::IndexCells()
{
  if (cellsIndexed) {
    return;
  }
  cellsIndexed = true;
  auto& br = worldState.GetEspm().GetBrowser();
  auto& cache = worldState.GetEspmCache();
  for (auto& lookup : br.GetDistinctRecordsByType(espm::CELL::kType)) {
    // A worldspace's persistent cell holds a grid too (0,0); it is not the
    // exterior cell there.
    if (lookup.rec->GetFlags() & kQuestAliasPersistentFlag) {
      continue;
    }
    auto cell = reinterpret_cast<const espm::CELL*>(lookup.rec);
    auto data = cell->GetData(cache);
    if (!data.hasGrid || (data.flags & kQuestAliasCellInterior) ||
        !data.locationId) {
      continue;
    }
    const uint32_t world = LocationalDataUtils::GetWorldOrCell(br, lookup);
    exteriorCells[{ world, data.gridX, data.gridY }] =
      lookup.ToGlobalId(data.locationId);
  }
}

uint32_t QuestAliasWorld::CellOf(uint32_t refId)
{
  auto& br = worldState.GetEspm().GetBrowser();
  auto lookup = br.LookupById(refId);
  if (!QuestAliasAsRefr(lookup)) {
    return 0;
  }
  auto group = espm::GetCellGroup(br, lookup.rec);
  uint32_t rawCell = 0;
  if (!group || !group->GetParentCELL(rawCell)) {
    return 0;
  }
  return espm::utils::GetMappedId(rawCell, *br.GetCombMapping(lookup.fileIdx));
}

uint32_t QuestAliasWorld::EditorLocationOf(uint32_t refId)
{
  auto& br = worldState.GetEspm().GetBrowser();
  auto& cache = worldState.GetEspmCache();
  auto lookup = br.LookupById(refId);
  auto refr = QuestAliasAsRefr(lookup);
  if (!refr) {
    return 0;
  }
  auto data = refr->GetData(cache);
  if (data.persistentLocationId) {
    return lookup.ToGlobalId(data.persistentLocationId);
  }

  const uint32_t cellId = CellOf(refId);
  auto cellLookup = br.LookupById(cellId);
  auto cell = espm::Convert<espm::CELL>(cellLookup.rec);
  if (!cell) {
    return 0;
  }
  auto cellData = cell->GetData(cache);
  if (cellData.locationId) {
    return cellLookup.ToGlobalId(cellData.locationId);
  }
  if ((cellLookup.rec->GetFlags() & kQuestAliasPersistentFlag) &&
      !(cellData.flags & kQuestAliasCellInterior) && data.loc) {
    IndexCells();
    const uint32_t world = LocationalDataUtils::GetWorldOrCell(br, lookup);
    const auto& pos = LocationalDataUtils::GetPos(data.loc);
    auto it = exteriorCells.find(
      { world, static_cast<int32_t>(std::floor(pos.x / kQuestAliasCellSize)),
        static_cast<int32_t>(std::floor(pos.y / kQuestAliasCellSize)) });
    if (it != exteriorCells.end()) {
      return it->second;
    }
  }
  return 0;
}

uint32_t QuestAliasWorld::CurrentLocationOf(uint32_t refId)
{
  auto& form = worldState.LookupFormById(refId);
  auto refr = dynamic_cast<MpObjectReference*>(form.get());
  if (!refr) {
    return EditorLocationOf(refId);
  }
  auto& br = worldState.GetEspm().GetBrowser();
  const uint32_t cellOrWorld =
    refr->GetCellOrWorld().ToFormId(worldState.espmFiles);
  auto lookup = br.LookupById(cellOrWorld);
  if (auto cell = espm::Convert<espm::CELL>(lookup.rec)) {
    auto data = cell->GetData(worldState.GetEspmCache());
    return data.locationId ? lookup.ToGlobalId(data.locationId) : 0;
  }
  if (lookup.rec && lookup.rec->GetType() == "WRLD") {
    IndexCells();
    const auto& pos = refr->GetPos();
    auto it = exteriorCells.find(
      { cellOrWorld,
        static_cast<int32_t>(std::floor(pos.x / kQuestAliasCellSize)),
        static_cast<int32_t>(std::floor(pos.y / kQuestAliasCellSize)) });
    return it == exteriorCells.end() ? 0 : it->second;
  }
  return 0;
}

uint32_t QuestAliasWorld::BaseOf(uint32_t refId)
{
  if (auto& form = worldState.LookupFormByIdNoLoad(refId)) {
    if (auto refr = dynamic_cast<MpObjectReference*>(form.get())) {
      return refr->GetBaseId();
    }
  }
  auto lookup = worldState.GetEspm().GetBrowser().LookupById(refId);
  auto refr = QuestAliasAsRefr(lookup);
  if (!refr) {
    return 0;
  }
  return lookup.ToGlobalId(refr->GetData(worldState.GetEspmCache()).baseId);
}

std::vector<uint32_t> QuestAliasWorld::BaseKeywordsOf(uint32_t refId)
{
  const uint32_t baseId = BaseOf(refId);
  if (!baseId) {
    return {};
  }
  auto lookup = worldState.GetEspm().GetBrowser().LookupById(baseId);
  return lookup.GetGlobalKeywordIds(worldState.GetEspmCache());
}

QuestAliasConditions::QuestAliasConditions(QuestAliasWorld& world_,
                                           QuestGameObject& quest_)
  : world(world_)
  , quest(quest_)
{
}

std::string QuestAliasConditions::FunctionName(uint16_t functionIndex)
{
  // The functions the alias conditions of Skyrim.esm and its four masters'
  // quests use most (measured 7 Dec 2026), named for the log.
  static const std::map<uint16_t, const char*> kNames = {
    { 1, "GetDistance" },
    { 14, "GetActorValue" },
    { 18, "GetCurrentTime" },
    { 35, "GetDisabled" },
    { 46, "GetDead" },
    { 56, "GetQuestRunning" },
    { 58, "GetStage" },
    { 59, "GetStageDone" },
    { 67, "GetInCell" },
    { 69, "GetIsRace" },
    { 70, "GetIsSex" },
    { 71, "GetInFaction" },
    { 72, "GetIsID" },
    { 74, "GetGlobalValue" },
    { 125, "IsGuard" },
    { 136, "GetIsReference" },
    { 161, "GetIsCurrentPackage" },
    { 180, "HasSameEditorLocAsRef" },
    { 181, "HasSameEditorLocAsRefAlias" },
    { 258, "HasAssociationType" },
    { 300, "IsInInterior" },
    { 353, "IsActor" },
    { 354, "IsEssential" },
    { 359, "GetInCurrentLoc" },
    { 360, "GetInCurrentLocAlias" },
    { 365, "IsChild" },
    { 403, "GetRelationshipRank" },
    { 426, "GetIsVoiceType" },
    { 444, "GetInCurrentLocFormList" },
    { 503, "GetAllowWorldInteractions" },
    { 560, "HasKeyword" },
    { 561, "HasRefType" },
    { 562, "LocationHasKeyword" },
    { 563, "LocationHasRefType" },
    { 565, "GetIsEditorLocation" },
    { 566, "GetIsAliasRef" },
    { 567, "GetIsEditorLocAlias" },
    { 605, "LocAliasIsLocation" },
    { 641, "IsUnique" },
    { 650, "IsLinkedTo" },
    { 651, "GetKeywordDataForCurrentLocation" },
  };
  auto it = kNames.find(functionIndex);
  return it == kNames.end()
    ? fmt::format("condition function {}", functionIndex)
    : fmt::format("{} ({})", it->second, functionIndex);
}

uint32_t QuestAliasConditions::AliasFill(int32_t aliasId) const
{
  auto alias = quest.GetAlias(aliasId);
  return alias ? alias->GetFilledId() : 0;
}

bool QuestAliasConditions::IsInFaction(uint32_t refId, uint32_t factionId)
{
  auto& worldState = quest.GetQuests().GetWorldState();
  auto& form = worldState.LookupFormById(refId);
  auto actor = dynamic_cast<MpActor*>(form.get());
  if (!actor) {
    return false;
  }
  return actor->IsInFaction(
    FormDesc::FromFormId(factionId, worldState.espmFiles));
}

std::optional<float> QuestAliasConditions::Value(const espm::CTDA& condition,
                                                 uint32_t subject,
                                                 bool subjectIsLocation,
                                                 std::string* whyUnknown)
{
  const auto params = condition.GetDefaultData();
  const auto& record = quest.record;
  const uint32_t formParam1 =
    params.firstParameter ? record.ToGlobalId(params.firstParameter) : 0;
  const uint32_t formParam2 =
    params.secondParameter ? record.ToGlobalId(params.secondParameter) : 0;
  const int32_t aliasParam1 = static_cast<int32_t>(params.firstParameter);
  const bool isRef = !subjectIsLocation && subject;
  auto& quests = quest.GetQuests();

  switch (condition.functionIndex) {
    case 72: // GetIsID
      return isRef && world.BaseOf(subject) == formParam1;
    case 136: // GetIsReference
      return isRef && subject == formParam1;
    case 566: // GetIsAliasRef
      return isRef && AliasFill(aliasParam1) == subject;
    case 565: // GetIsEditorLocation
      return isRef && world.EditorLocationOf(subject) == formParam1;
    case 567: { // GetIsEditorLocAlias
      const uint32_t location = AliasFill(aliasParam1);
      return isRef && location && world.EditorLocationOf(subject) == location;
    }
    case 605: // LocAliasIsLocation
      return AliasFill(aliasParam1) == formParam2;
    case 180:   // HasSameEditorLocAsRef
    case 181: { // HasSameEditorLocAsRefAlias
      const uint32_t other =
        condition.functionIndex == 180 ? formParam1 : AliasFill(aliasParam1);
      if (!isRef || !other) {
        return false;
      }
      const uint32_t mine = world.LocationOrParentWithKeyword(
        world.EditorLocationOf(subject), formParam2);
      return mine &&
        mine ==
        world.LocationOrParentWithKeyword(world.EditorLocationOf(other),
                                          formParam2);
    }
    case 562: // LocationHasKeyword
      return subjectIsLocation &&
        world.LocationHasKeyword(subject, formParam1);
    case 563: // LocationHasRefType
      return subjectIsLocation &&
        world.LocationHasRefType(subject, formParam1);
    case 560: { // HasKeyword
      if (subjectIsLocation) {
        return world.LocationHasKeyword(subject, formParam1);
      }
      auto keywords = world.BaseKeywordsOf(subject);
      return std::find(keywords.begin(), keywords.end(), formParam1) !=
        keywords.end();
    }
    case 561: // HasRefType
      return isRef && world.RefHasRefType(subject, formParam1);
    case 650: // IsLinkedTo
      return isRef && world.IsLinkedTo(subject, formParam1, formParam2);
    case 67: // GetInCell
      return isRef && world.CellOf(subject) == formParam1;
    case 71: // GetInFaction
      return isRef && IsInFaction(subject, formParam1);
    case 56: { // GetQuestRunning
      auto other = quests.Get(formParam1);
      return other && other->IsRunning();
    }
    case 58: { // GetStage
      auto other = quests.Get(formParam1);
      return static_cast<float>(other ? other->GetCurrentStage() : 0);
    }
    case 59: { // GetStageDone
      auto other = quests.Get(formParam1);
      return other &&
        other->IsStageDone(static_cast<int32_t>(params.secondParameter));
    }
    default:
      break;
  }
  *whyUnknown = fmt::format("a condition uses {}, which the server does not "
                            "test",
                            FunctionName(condition.functionIndex));
  return std::nullopt;
}

std::optional<bool> QuestAliasConditions::Hold(
  const std::vector<espm::CTDA>& conditions, uint32_t subject,
  bool subjectIsLocation, std::string* whyUnknown)
{
  constexpr uint8_t kOr = 0x01;
  constexpr uint8_t kUseGlobal = 0x04;
  constexpr uint8_t kSwapSubject = 0x10;

  bool groupHolds = false;
  for (size_t i = 0; i < conditions.size(); ++i) {
    const auto& condition = conditions[i];
    const auto flags = static_cast<uint8_t>(condition.GetFlags());
    const bool last = i + 1 == conditions.size();
    const bool joinsNext = (flags & kOr) && !last;

    if (!groupHolds) {
      if (flags & (kUseGlobal | kSwapSubject)) {
        *whyUnknown =
          fmt::format("a condition ({}) {}, which the server does not test",
                      FunctionName(condition.functionIndex),
                      (flags & kUseGlobal) ? "is compared with a global"
                                           : "swaps its subject and target");
        return std::nullopt;
      }

      uint32_t runOn = subject;
      bool runOnLocation = subjectIsLocation;
      switch (condition.runOnType) {
        case espm::CTDA::RunOnTypeFlags::Subject:
          break;
        case espm::CTDA::RunOnTypeFlags::QuestAlias: {
          // The alias is Parameter #3, the field after Reference (xEdit
          // wbDefinitionsTES5 CTDA); Reference is 0 on these.
          auto alias = quest.GetAlias(condition.unknown2);
          runOn = alias ? alias->GetFilledId() : 0;
          runOnLocation = alias && alias->IsLocationAlias();
          break;
        }
        case espm::CTDA::RunOnTypeFlags::Reference:
          runOn = condition.reference
            ? quest.record.ToGlobalId(
                static_cast<uint32_t>(condition.reference))
            : 0;
          runOnLocation = false;
          break;
        default:
          *whyUnknown = fmt::format(
            "a condition ({}) runs on its {} (run on type {}), which the "
            "server does not test",
            FunctionName(condition.functionIndex),
            condition.runOnType == espm::CTDA::RunOnTypeFlags::EventData
              ? "event's data"
              : "target",
            static_cast<uint32_t>(condition.runOnType));
          return std::nullopt;
      }

      auto value = Value(condition, runOn, runOnLocation, whyUnknown);
      if (!value) {
        return std::nullopt;
      }
      const float a = *value;
      const float b = condition.comparisonValue;
      bool holds = false;
      switch (condition.GetOperator()) {
        case espm::CTDA::Operator::EqualTo:
          holds = a == b;
          break;
        case espm::CTDA::Operator::NotEqualTo:
          holds = a != b;
          break;
        case espm::CTDA::Operator::GreaterThen:
          holds = a > b;
          break;
        case espm::CTDA::Operator::GreaterThenOrEqualTo:
          holds = a >= b;
          break;
        case espm::CTDA::Operator::LessThen:
          holds = a < b;
          break;
        case espm::CTDA::Operator::LessThenOrEqualTo:
          holds = a <= b;
          break;
      }
      groupHolds = holds;
    }

    if (!joinsNext) {
      if (!groupHolds) {
        return false;
      }
      groupHolds = false;
    }
  }
  return true;
}
