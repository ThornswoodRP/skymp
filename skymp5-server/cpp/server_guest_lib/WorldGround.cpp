#include "WorldGround.h"
#include "NiPoint3.h"
#include "libespm/CELL.h"
#include "libespm/CombineBrowser.h"
#include "libespm/CompressedFieldsCache.h"
#include "libespm/Convert.h"
#include "libespm/GroupUtils.h"
#include "libespm/IterateFields.h"
#include "libespm/LookupResult.h"
#include "libespm/RecordHeader.h"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace {
constexpr uint32_t kDeleted = 0x20;
// An exterior cell is 4096 units square, its grid counted from the origin.
constexpr float kCellSize = 4096.f;

void KeepLowest(float& lowest, float z)
{
  lowest = std::min(lowest, z);
}
}

void WorldGround::Read(const espm::CombineBrowser& br)
{
  read = true;
  interiors.clear();
  exteriors.clear();
  // Its own cache: the unpacked terrain and navmeshes are let go after.
  espm::CompressedFieldsCache cache;

  // NVNM: version, a value, the worldspace (0 for an interior), the cell
  // (or an exterior's grid), the vertex count, then the vertices as three
  // floats each.
  for (const auto& lookup : br.GetDistinctRecordsByType("NAVM")) {
    if (lookup.rec->GetFlags() & kDeleted) {
      continue;
    }
    espm::IterateFields_(
      lookup.rec,
      [&](const char* type, uint32_t size, const char* data) {
        if (std::memcmp(type, "NVNM", 4) || size < 20) {
          return;
        }
        uint32_t world = 0, cell = 0;
        int32_t count = 0;
        std::memcpy(&world, data + 8, 4);
        std::memcpy(&cell, data + 12, 4);
        std::memcpy(&count, data + 16, 4);
        if (world || count <= 0 ||
            20 + 12 * static_cast<uint64_t>(count) > size) {
          return;
        }
        auto [it, added] =
          interiors.emplace(lookup.ToGlobalId(cell), INFINITY);
        for (int32_t i = 0; i < count; ++i) {
          float z = 0;
          std::memcpy(&z, data + 20 + 12 * i + 8, 4);
          KeepLowest(it->second, z);
        }
      },
      cache);
  }

  // VHGT: an offset, then 33 by 33 steps, each row starting from the first
  // point of the row before; every value is in units of 8.
  for (const auto& lookup : br.GetDistinctRecordsByType("LAND")) {
    if (lookup.rec->GetFlags() & kDeleted) {
      continue;
    }
    const auto worldGroup = espm::GetExteriorWorldGroup(br, lookup.rec);
    const auto cellGroup = espm::GetCellGroup(br, lookup.rec);
    uint32_t world = 0, cell = 0;
    if (!worldGroup || !worldGroup->GetParentWRLD(world) || !cellGroup ||
        !cellGroup->GetParentCELL(cell)) {
      continue;
    }
    const auto cellRecord =
      espm::Convert<espm::CELL>(br.LookupById(lookup.ToGlobalId(cell)).rec);
    if (!cellRecord) {
      continue;
    }
    const auto cellData = cellRecord->GetData(cache);
    if (!cellData.hasGrid) {
      continue;
    }
    espm::IterateFields_(
      lookup.rec,
      [&](const char* type, uint32_t size, const char* data) {
        if (std::memcmp(type, "VHGT", 4) || size < 4 + 33 * 33) {
          return;
        }
        float offset = 0;
        std::memcpy(&offset, data, 4);
        const auto steps = reinterpret_cast<const int8_t*>(data + 4);
        float lowest = INFINITY;
        float rowStart = offset;
        for (int row = 0; row < 33; ++row) {
          rowStart += steps[row * 33];
          float height = rowStart;
          KeepLowest(lowest, height);
          for (int column = 1; column < 33; ++column) {
            height += steps[row * 33 + column];
            KeepLowest(lowest, height);
          }
        }
        exteriors[{ lookup.ToGlobalId(world), cellData.gridX,
                    cellData.gridY }] = lowest * 8;
      },
      cache);
  }
}

std::optional<float> WorldGround::Lowest(const espm::CombineBrowser& br,
                                         uint32_t cellOrWorld,
                                         const NiPoint3& pos)
{
  if (!read) {
    Read(br);
  }
  const auto place = br.LookupById(cellOrWorld);
  if (!place.rec) {
    return std::nullopt;
  }
  if (place.rec->GetType() == "CELL") {
    const auto found = interiors.find(cellOrWorld);
    if (found == interiors.end() || !std::isfinite(found->second)) {
      return std::nullopt;
    }
    return found->second;
  }
  if (!std::isfinite(pos.x) || !std::isfinite(pos.y)) {
    return std::nullopt;
  }
  const auto found = exteriors.find(
    { cellOrWorld, static_cast<int32_t>(std::floor(pos.x / kCellSize)),
      static_cast<int32_t>(std::floor(pos.y / kCellSize)) });
  if (found == exteriors.end() || !std::isfinite(found->second)) {
    return std::nullopt;
  }
  return found->second;
}
