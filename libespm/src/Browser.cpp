#include "libespm/Browser.h"
#include "libespm/ACHR.h"
#include "libespm/ARMO.h"
#include "libespm/CELL.h"
#include "libespm/COBJ.h"
#include "libespm/COLL.h"
#include "libespm/CellOrGridPos.h"
#include "libespm/CompressedFieldsCache.h"
#include "libespm/FACT.h"
#include "libespm/GMST.h"
#include "libespm/GroupDataInternal.h"
#include "libespm/GroupUtils.h"
#include "libespm/IDLE.h"
#include "libespm/KYWD.h"
#include "libespm/LCRT.h"
#include "libespm/LCTN.h"
#include "libespm/NAVM.h"
#include "libespm/NavMeshKey.h"
#include "libespm/QUST.h"
#include "libespm/RACE.h"
#include "libespm/REFR.h"
#include "libespm/RELA.h"
#include "libespm/RecordHeader.h"
#include "libespm/RefrKey.h"
#include "libespm/WRLD.h"
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstring>
#include <functional>
#include <optional>
#include <stdexcept>
#include <unordered_map>
#include <vector>

namespace espm {

struct Browser::Impl
{
  // Each header is preceded by a four-byte record type and data size.
  static constexpr size_t prefix = 8;
  static constexpr size_t minBytes = prefix + sizeof(RecordHeader);

  const char* buf = nullptr;
  size_t length = 0;

  size_t pos = 0;
  uint32_t fiDataSizeOverride = 0;

  // Thornswood #9718. Keep the parent and ID in one index instead of
  // allocating a second hash table entry for every physical record.
  struct Entry
  {
    const RecordHeader* record = nullptr;
    const GroupStack* parents = nullptr;
  };
  std::unordered_map<uint32_t, Entry> recById;
  std::unordered_map<uint64_t, std::vector<const RecordHeader*>> navmeshes;
  std::unordered_map<uint64_t, std::vector<const RecordHeader*>>
    cellOrWorldChildren;
  std::unordered_map<const GroupHeader*, const GroupDataInternal*>
    groupDataByGroupPtr;
  // A later duplicate wins by ID. The original still has its own parents.
  std::unordered_map<const RecordHeader*, const GroupStack*> earlierParents;
  std::vector<const RecordHeader*> objectReferences;
  std::vector<const RecordHeader*> armor;
  std::vector<const RecordHeader*> constructibleObjects;
  std::vector<const RecordHeader*> idles;
  std::vector<const RecordHeader*> keywords;
  // THORNSWOOD (Thornswood #9077).
  std::vector<const RecordHeader*> collisionLayers;
  std::vector<const RecordHeader*> locationRefTypes;
  std::vector<const RecordHeader*> locations;
  std::vector<const RecordHeader*> factions;
  std::vector<const RecordHeader*> quests;
  std::vector<const RecordHeader*> worlds;
  std::vector<const RecordHeader*> cells;
  std::vector<const RecordHeader*> navmeshRecords;
  // THORNSWOOD (Thornswood #8935). Exterior cells' terrain.
  std::vector<const RecordHeader*> lands;
  // THORNSWOOD (Thornswood #9063). Game settings, which the server's damage
  // formula reads by editor id (WorldState::GetGameSetting).
  std::vector<const RecordHeader*> gameSettings;
  std::vector<const RecordHeader*> races;
  // THORNSWOOD (Thornswood #8190)
  std::vector<const RecordHeader*> relationships;
  std::array<uint32_t, 256> highestLocalId{};

  GroupStack grStack;
  std::vector<std::unique_ptr<GroupStack>> grStackCopies;
  std::vector<std::unique_ptr<GroupDataInternal>> grDataHolder;

  CompressedFieldsCache dummyCache;

  // may return null
  const GroupStack* GetParentGroupsOptional(
    const RecordHeader* rec) const noexcept
  {
    // CombineBrowser can ask every plugin about the same record. Check
    // the buffer before reading the ID and require the exact header,
    // since another plugin can use the same ID.
    if (!rec || length < minBytes) {
      return nullptr;
    }
    const auto lastHeaderOffset = length - sizeof(RecordHeader);
    const std::less<const void*> before;
    if (before(rec, buf + prefix) || before(buf + lastHeaderOffset, rec)) {
      return nullptr;
    }
    // An address inside a field can still belong to another browser.
    // Read the candidate ID as bytes until the header matches.
    uint32_t id;
    const auto* bytes = reinterpret_cast<const char*>(rec);
    std::memcpy(&id, bytes + offsetof(RecordHeader, id), sizeof(id));
    const auto it = recById.find(id);
    if (it != recById.end() && it->second.record == rec) {
      return it->second.parents;
    }
    if (earlierParents.empty()) {
      return nullptr;
    }
    const auto older = earlierParents.find(rec);
    return older == earlierParents.end() ? nullptr : older->second;
  }

  // may return null
  const std::vector<const void*>* GetSubsOptional(
    const GroupHeader* rec) const noexcept
  {
    const auto it = groupDataByGroupPtr.find(rec);
    if (it == groupDataByGroupPtr.end()) {
      return nullptr;
    }
    return &it->second->subs;
  }
};

Browser::Browser(const void* fileContent, size_t length)
  : pImpl(std::make_unique<Impl>())
{
  pImpl->buf = static_cast<const char*>(fileContent);
  pImpl->length = length;
  // Reserve no more references than this file could possibly contain.
  pImpl->objectReferences.reserve(
    std::min<size_t>(100'000, length / Impl::minBytes));
  while (ReadAny(nullptr))
    ;
  pImpl->dummyCache.data.clear();
}

Browser::~Browser() = default;

const RecordHeader* Browser::LookupById(uint32_t formId) const noexcept
{
  auto it = pImpl->recById.find(formId);
  if (it == pImpl->recById.end()) {
    return nullptr;
  }
  return it->second.record;
}

std::pair<const RecordHeader**, size_t> Browser::FindNavMeshes(
  uint32_t worldSpaceId, CellOrGridPos cellOrGridPos) const noexcept
{
  try {
    auto& vec = pImpl->navmeshes.at(NavMeshKey(worldSpaceId, cellOrGridPos));
    return { vec.data(), vec.size() };
  } catch (const std::out_of_range&) {
    return { nullptr, 0 };
  }
}

const std::vector<const RecordHeader*>& Browser::GetRecordsByType(
  const char* type) const
{
  if (!std::strcmp(type, espm::REFR::kType)) {
    return pImpl->objectReferences;
  }
  if (!std::strcmp(type, espm::ARMO::kType)) {
    return pImpl->armor;
  }
  if (!std::strcmp(type, espm::COBJ::kType)) {
    return pImpl->constructibleObjects;
  }
  if (!std::strcmp(type, espm::IDLE::kType)) {
    return pImpl->idles;
  }
  if (!std::strcmp(type, espm::COLL::kType)) {
    return pImpl->collisionLayers;
  }
  if (!std::strcmp(type, espm::KYWD::kType)) {
    return pImpl->keywords;
  }
  if (!std::strcmp(type, espm::LCRT::kType)) {
    return pImpl->locationRefTypes;
  }
  if (!std::strcmp(type, espm::LCTN::kType)) {
    return pImpl->locations;
  }
  if (!std::strcmp(type, espm::FACT::kType)) {
    return pImpl->factions;
  }
  if (!std::strcmp(type, espm::QUST::kType)) {
    return pImpl->quests;
  }
  if (!std::strcmp(type, espm::WRLD::kType)) {
    return pImpl->worlds;
  }
  if (!std::strcmp(type, espm::CELL::kType)) {
    return pImpl->cells;
  }
  if (!std::strcmp(type, "NAVM")) {
    return pImpl->navmeshRecords;
  }
  if (!std::strcmp(type, "LAND")) {
    return pImpl->lands;
  }
  if (!std::strcmp(type, espm::GMST::kType)) {
    return pImpl->gameSettings;
  }
  if (!std::strcmp(type, espm::RACE::kType)) {
    return pImpl->races;
  }
  if (!std::strcmp(type, espm::RELA::kType)) {
    return pImpl->relationships;
  }
  throw std::runtime_error(
    "GetRecordsByType currently supports only REFR, ARMO, "
    "COBJ, IDLE, COLL, KYWD, LCRT, LCTN, FACT, QUST, WRLD, CELL, "
    "NAVM, LAND, GMST, RACE and RELA records");
}

const std::vector<const RecordHeader*>& Browser::GetRecordsAtPos(
  uint32_t cellOrWorld, int16_t cellX, int16_t cellY) const
{
  const auto it =
    pImpl->cellOrWorldChildren.find(RefrKey(cellOrWorld, cellX, cellY));
  if (it == pImpl->cellOrWorldChildren.end()) {
    const static std::vector<const RecordHeader*> g_defaultValue{};
    return g_defaultValue;
  }
  return it->second;
}

const GroupStack* Browser::GetParentGroupsOptional(
  const RecordHeader* rec) const
{
  return pImpl->GetParentGroupsOptional(rec);
}

const GroupStack& Browser::GetParentGroupsEnsured(
  const RecordHeader* rec) const
{
  const auto opt = GetParentGroupsOptional(rec);
  if (!opt) {
    throw std::runtime_error("espm::Browser: no parent groups for record");
  }
  return *opt;
}

const std::vector<const void*>* Browser::GetSubsOptional(
  const GroupHeader* group) const
{
  return pImpl->GetSubsOptional(group);
}

const std::vector<const void*>& Browser::GetSubsEnsured(
  const GroupHeader* group) const
{
  const auto opt = GetSubsOptional(group);
  if (!opt) {
    throw std::runtime_error("espm::Browser: no subs for record");
  }
  return *opt;
}

uint32_t Browser::GetHighestLocalId(uint8_t topByte) const noexcept
{
  return pImpl->highestLocalId[topByte];
}

bool Browser::ReadAny(const GroupStack* parentGrStack)
{
  if (pImpl->pos >= pImpl->length) {
    return false;
  }

  const char* pType = static_cast<const char*>(pImpl->buf + pImpl->pos);
  pImpl->pos += 4;
  const uint32_t* pDataSize =
    reinterpret_cast<const uint32_t*>(pImpl->buf + pImpl->pos);
  pImpl->pos += 4;

  const bool isGrup = !std::memcmp(pType, "GRUP", 4);
  if (isGrup) {
    // Read group header
    const auto grHeader =
      reinterpret_cast<const GroupHeader*>(pImpl->buf + pImpl->pos);

    const auto grData = new GroupDataInternal;
    pImpl->grDataHolder.emplace_back(grData);
    pImpl->groupDataByGroupPtr.emplace(grHeader, grData);

    pImpl->pos += sizeof(GroupHeader);
    const size_t end = pImpl->pos + *pDataSize - 24;

    pImpl->grStack.push_back(grHeader);
    auto p = new GroupStack(pImpl->grStack);
    pImpl->grStackCopies.emplace_back(p);
    while (pImpl->pos < end) {
      const char* nextSub = &pImpl->buf[pImpl->pos];
      if (ReadAny(p)) {
        grData->subs.push_back(nextSub);
      }
    }
    pImpl->grStack.pop_back();
  } else {
    // Read record header
    const auto recHeader =
      reinterpret_cast<const RecordHeader*>(pImpl->buf + pImpl->pos);
    auto& entry = pImpl->recById[recHeader->id];
    if (entry.record && entry.parents) {
      pImpl->earlierParents.emplace(entry.record, entry.parents);
    }
    entry = { recHeader, parentGrStack };
    auto& highest = pImpl->highestLocalId[recHeader->id >> 24];
    highest = std::max(highest, recHeader->id & 0x00FFFFFF);

    Type t = recHeader->GetType();
    if (utils::Is<espm::REFR>(t) || utils::Is<espm::ACHR>(t)) {
      pImpl->objectReferences.push_back(recHeader);
      const auto refr = reinterpret_cast<const REFR*>(recHeader);

      CompressedFieldsCache dummyCache;
      const auto data = refr->GetData(dummyCache);

      if (data.loc) {
        const int16_t x = static_cast<int16_t>(data.loc->pos[0] / 4096);
        const int16_t y = static_cast<int16_t>(data.loc->pos[1] / 4096);
        const auto cellOrWorld = GetWorldOrCell(*this, refr);
        const RefrKey refrKey(cellOrWorld, x, y);
        pImpl->cellOrWorldChildren[refrKey].push_back(refr);
      }
    }

    if (utils::Is<espm::ARMO>(t)) {
      pImpl->armor.push_back(recHeader);
    }

    if (utils::Is<espm::COBJ>(t)) {
      pImpl->constructibleObjects.push_back(recHeader);
    }

    if (utils::Is<espm::IDLE>(t)) {
      pImpl->idles.push_back(recHeader);
    }

    if (utils::Is<espm::KYWD>(t)) {
      pImpl->keywords.push_back(recHeader);
    }

    if (utils::Is<espm::COLL>(t)) {
      pImpl->collisionLayers.push_back(recHeader);
    }

    if (utils::Is<espm::LCRT>(t)) {
      pImpl->locationRefTypes.push_back(recHeader);
    }

    if (utils::Is<espm::LCTN>(t)) {
      pImpl->locations.push_back(recHeader);
    }

    if (utils::Is<espm::FACT>(t)) {
      pImpl->factions.push_back(recHeader);
    }

    if (t == "NAVM") {
      pImpl->navmeshRecords.push_back(recHeader);
    }
    if (t == "LAND") {
      pImpl->lands.push_back(recHeader);
    }
    if (utils::Is<espm::GMST>(t)) {
      pImpl->gameSettings.push_back(recHeader);
    }
    if (utils::Is<espm::NAVM>(t)) {
      auto nvnm = reinterpret_cast<const NAVM*>(recHeader);

      auto& v = pImpl->navmeshes[NavMeshKey(
        nvnm->GetData(pImpl->dummyCache).worldSpaceId,
        nvnm->GetData(pImpl->dummyCache).cellOrGridPos)];
      v.push_back(nvnm);
    }

    if (utils::Is<espm::RACE>(t)) {
      pImpl->races.push_back(recHeader);
    }

    if (utils::Is<espm::RELA>(t)) {
      pImpl->relationships.push_back(recHeader);
    }

    if (utils::Is<espm::QUST>(t)) {
      pImpl->quests.push_back(recHeader);
    }

    if (utils::Is<espm::WRLD>(t)) {
      pImpl->worlds.push_back(recHeader);
    }

    if (utils::Is<espm::CELL>(t)) {
      pImpl->cells.push_back(recHeader);
    }

    pImpl->pos += sizeof(RecordHeader) + *pDataSize;
  }
  return true;
}

}
