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
#include <set>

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
  // A location's parents end at a top location, or come back on themselves
  // in a plugin whose parents name each other.
  std::set<uint32_t> seen;
  while (locationId && seen.insert(locationId).second) {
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
    if (!data.hasGrid || (data.flags & kQuestAliasCellInterior)) {
      continue;
    }
    const uint32_t world = LocationalDataUtils::GetWorldOrCell(br, lookup);
    exteriorCells[{ world, data.gridX, data.gridY }] =
      lookup.ToGlobalId(lookup.rec->GetId());
  }
}

uint32_t QuestAliasWorld::ExteriorCellAt(uint32_t worldId, float x, float y)
{
  IndexCells();
  auto it = exteriorCells.find(
    { worldId, static_cast<int32_t>(std::floor(x / kQuestAliasCellSize)),
      static_cast<int32_t>(std::floor(y / kQuestAliasCellSize)) });
  return it == exteriorCells.end() ? 0 : it->second;
}

uint32_t QuestAliasWorld::LocationOfCell(uint32_t cellId)
{
  auto lookup = worldState.GetEspm().GetBrowser().LookupById(cellId);
  auto cell = espm::Convert<espm::CELL>(lookup.rec);
  if (!cell) {
    return 0;
  }
  const uint32_t raw = cell->GetData(worldState.GetEspmCache()).locationId;
  return raw ? lookup.ToGlobalId(raw) : 0;
}

bool QuestAliasWorld::IsOrIsIn(uint32_t location, uint32_t ancestor)
{
  // The parents of a location, until one is the ancestor or the chain ends
  // (or comes back on itself, which a plugin could make).
  std::set<uint32_t> seen;
  while (location && seen.insert(location).second) {
    if (location == ancestor) {
      return true;
    }
    location = ParentLocationOf(location);
  }
  return false;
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
    const uint32_t world = LocationalDataUtils::GetWorldOrCell(br, lookup);
    const auto& pos = LocationalDataUtils::GetPos(data.loc);
    return LocationOfCell(ExteriorCellAt(world, pos.x, pos.y));
  }
  return 0;
}

uint32_t QuestAliasWorld::CurrentLocationOf(uint32_t refId)
{
  auto& form = worldState.LookupFormById(refId);
  if (!dynamic_cast<MpObjectReference*>(form.get())) {
    return EditorLocationOf(refId);
  }
  return LocationOfCell(CurrentCellOf(refId));
}

uint32_t QuestAliasWorld::CurrentCellOf(uint32_t refId)
{
  auto& br = worldState.GetEspm().GetBrowser();
  auto& form = worldState.LookupFormById(refId);
  if (auto refr = dynamic_cast<MpObjectReference*>(form.get())) {
    const uint32_t cellOrWorld =
      refr->GetCellOrWorld().ToFormId(worldState.espmFiles);
    auto lookup = br.LookupById(cellOrWorld);
    if (espm::Convert<espm::CELL>(lookup.rec)) {
      return cellOrWorld;
    }
    if (lookup.rec && lookup.rec->GetType() == "WRLD") {
      const auto& pos = refr->GetPos();
      return ExteriorCellAt(cellOrWorld, pos.x, pos.y);
    }
    return 0;
  }

  // Not a form the server has: where its plugin places it, the exterior
  // cell at its position for a reference in a worldspace's persistent cell.
  const uint32_t cellId = CellOf(refId);
  auto cellLookup = br.LookupById(cellId);
  auto cell = espm::Convert<espm::CELL>(cellLookup.rec);
  if (!cell || !(cellLookup.rec->GetFlags() & kQuestAliasPersistentFlag) ||
      (cell->GetData(worldState.GetEspmCache()).flags &
       kQuestAliasCellInterior)) {
    return cellId;
  }
  auto lookup = br.LookupById(refId);
  auto refr = QuestAliasAsRefr(lookup);
  auto data = refr->GetData(worldState.GetEspmCache());
  if (!data.loc) {
    return cellId;
  }
  const auto& pos = LocationalDataUtils::GetPos(data.loc);
  const uint32_t exterior = ExteriorCellAt(
    LocationalDataUtils::GetWorldOrCell(br, lookup), pos.x, pos.y);
  return exterior ? exterior : cellId;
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
