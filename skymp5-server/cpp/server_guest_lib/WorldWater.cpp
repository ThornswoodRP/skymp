#include "WorldWater.h"
#include "MpObjectReference.h"
#include "WorldState.h"
#include "libespm/CELL.h"
#include "libespm/Convert.h"
#include "libespm/GroupUtils.h"
#include "libespm/IterateFields.h"
#include "libespm/LookupResult.h"
#include "libespm/ObjectBounds.h"
#include "libespm/REFR.h"
#include "libespm/WRLD.h"
#include <cmath>
#include <cstring>
#include <limits>
#include <unordered_set>

namespace {
constexpr uint32_t kWaterDeletedFlag = 0x20;
constexpr uint32_t kWaterInitiallyDisabledFlag = 0x800;
constexpr float kWaterCellSize = 4096.f;
constexpr float kToRadians = 0.017453292519943295f;

bool UsableWaterHeight(float value)
{
  // XCLW uses FLT_MAX for an inherited level, -2^31 or -FLT_MAX for
  // absent water. Some legacy records also carry unsigned sentinels.
  return std::isfinite(value) && std::abs(value) < 1'000'000.f;
}

bool FiniteWaterPoint(const NiPoint3& v)
{
  return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

std::optional<float> InheritedWorldWater(const espm::CombineBrowser& browser,
                                        espm::CompressedFieldsCache& cache,
                                        uint32_t worldId)
{
  std::unordered_set<uint32_t> seen;
  while (worldId && seen.insert(worldId).second) {
    const auto lookup = browser.LookupById(worldId);
    if (!lookup.rec || lookup.rec->GetFlags() & kWaterDeletedFlag ||
        lookup.rec->GetType() != espm::WRLD::kType) return std::nullopt;
    uint32_t parent = 0;
    uint16_t use = 0;
    float level = std::numeric_limits<float>::quiet_NaN();
    bool hasType = false;
    espm::IterateFields_(lookup.rec, [&](const char* type, uint32_t size,
                                         const char* data) {
      if (size >= 4 && !std::memcmp(type, "WNAM", 4)) {
        std::memcpy(&parent, data, 4);
      } else if (size >= 2 && !std::memcmp(type, "PNAM", 4)) {
        std::memcpy(&use, data, 2);
      } else if (size >= 4 && !std::memcmp(type, "NAM2", 4)) {
        uint32_t id = 0;
        std::memcpy(&id, data, 4);
        hasType = id != 0;
      } else if (size >= 8 && !std::memcmp(type, "DNAM", 4)) {
        std::memcpy(&level, data + 4, 4);
      }
    }, cache);
    if (parent && (use & 1u)) {
      worldId = lookup.ToGlobalId(parent);
      continue;
    }
    if (!hasType && !(parent && (use & 8u))) return std::nullopt;
    return UsableWaterHeight(level) ? std::optional<float>(level) : std::nullopt;
  }
  return std::nullopt;
}
}

std::optional<float> WorldWater::PlacedWater::SurfaceAt(
  const NiPoint3& point) const
{
  if (!FiniteWaterPoint(point) || !FiniteWaterPoint(pos) ||
      !FiniteWaterPoint(angles) || !std::isfinite(scale) || scale <= 0.f) {
    return std::nullopt;
  }
  // Same NiMatrix3 Euler convention as the client's existing placed-water
  // probe: intersect the vertical line with the water surface, then map
  // that intersection back into the actual model footprint.
  const float sx = std::sin(angles.x), cx = std::cos(angles.x);
  const float sy = std::sin(angles.y), cy = std::cos(angles.y);
  const float sz = std::sin(angles.z), cz = std::cos(angles.z);
  const float nx = -sy, ny = sx * cy, nz = cx * cy;
  if (std::abs(nz) < 0.000001f) return std::nullopt;
  const float dx = point.x - pos.x, dy = point.y - pos.y;
  const float dz = -(nx * dx + ny * dy) / nz;
  const float x = (cy * cz * dx + (sx * sy * cz - cx * sz) * dy +
                   (cx * sy * cz + sx * sz) * dz) / scale;
  const float y = (cy * sz * dx + (sx * sy * sz + cx * cz) * dy +
                   (cx * sy * sz - sx * cz) * dz) / scale;
  if (!std::isfinite(x) || !std::isfinite(y) ||
      x < bounds[0] || y < bounds[1] || x > bounds[2] || y > bounds[3]) {
    return std::nullopt;
  }
  const float level = pos.z + dz;
  return UsableWaterHeight(level) ? std::optional<float>(level) : std::nullopt;
}

void WorldWater::Read(const espm::CombineBrowser& browser)
{
  interiors.clear();
  exteriors.clear();
  placed.clear();
  espm::CompressedFieldsCache cache;
  std::unordered_map<uint32_t, std::optional<float>> worldLevels;
  for (const auto& lookup : browser.GetDistinctRecordsByType("CELL")) {
    if (lookup.rec->GetFlags() & kWaterDeletedFlag) continue;
    const auto cell = espm::Convert<espm::CELL>(lookup.rec);
    const auto data = cell->GetData(cache);
    if (!(data.flags & espm::CELL::HasWater)) continue;
    float level = std::numeric_limits<float>::quiet_NaN();
    espm::IterateFields_(lookup.rec, [&](const char* type, uint32_t size,
                                         const char* field) {
      if (size >= 4 && !std::memcmp(type, "XCLW", 4)) {
        std::memcpy(&level, field, 4);
      }
    }, cache);
    if (data.flags & espm::CELL::Interior) {
      if (UsableWaterHeight(level)) interiors[lookup.ToGlobalId(cell->GetId())] = level;
      continue;
    }
    uint32_t world = 0;
    const auto worldGroup = espm::GetExteriorWorldGroup(browser, lookup.rec);
    if (!data.hasGrid || !worldGroup || !worldGroup->GetParentWRLD(world)) continue;
    world = lookup.ToGlobalId(world);
    if (level == std::numeric_limits<float>::max()) {
      auto found = worldLevels.find(world);
      if (found == worldLevels.end()) {
        found = worldLevels.emplace(world, InheritedWorldWater(browser, cache, world)).first;
      }
      if (found->second) level = *found->second;
    }
    if (UsableWaterHeight(level)) exteriors[{world, data.gridX, data.gridY}] = level;
  }

  // Water activators are uncommon. Cache each base's decision so scanning
  // the actual placed references does not re-read the same base's fields.
  std::unordered_map<uint32_t, std::optional<std::array<float, 4>>> waterBases;
  for (const auto& lookup : browser.GetDistinctRecordsByType("REFR")) {
    if (lookup.rec->GetType() != espm::REFR::kType ||
        lookup.rec->GetFlags() & kWaterDeletedFlag) continue;
    const auto ref = espm::Convert<espm::REFR>(lookup.rec);
    const auto data = ref->GetData(cache);
    if (!data.loc || !data.baseId) continue;
    const auto baseId = lookup.ToGlobalId(data.baseId);
    auto found = waterBases.find(baseId);
    if (found == waterBases.end()) {
      std::optional<std::array<float, 4>> bounds;
      const auto base = browser.LookupById(baseId);
      if (base.rec && base.rec->GetType() == "ACTI" &&
          !(base.rec->GetFlags() & kWaterDeletedFlag)) {
        uint32_t water = 0;
        espm::IterateFields_(base.rec, [&](const char* type, uint32_t size,
                                           const char* field) {
          if (size >= 4 && !std::memcmp(type, "WNAM", 4)) {
            std::memcpy(&water, field, 4);
          }
        }, cache);
        if (water) {
          const auto box = espm::GetObjectBounds(base.rec, cache);
          if (box && box->pos1[0] < box->pos2[0] && box->pos1[1] < box->pos2[1]) {
            bounds = std::array<float, 4>{
              float(box->pos1[0]), float(box->pos1[1]),
              float(box->pos2[0]), float(box->pos2[1]) };
          }
        }
      }
      found = waterBases.emplace(baseId, bounds).first;
    }
    if (!found->second) continue;
    const auto place = lookup.ToGlobalId(espm::GetWorldOrCell(browser, lookup.rec));
    if (!place) continue;
    const auto* loc = data.loc;
    placed[place].push_back({lookup.ToGlobalId(ref->GetId()),
      {loc->pos[0], loc->pos[1], loc->pos[2]},
      {loc->rotRadians[0], loc->rotRadians[1], loc->rotRadians[2]},
      data.scale, *found->second});
  }
  read = true;
}

std::optional<float> WorldWater::Depth(WorldState& world, uint32_t cellOrWorld,
                                      const NiPoint3& pos)
{
  if (!FiniteWaterPoint(pos) || !world.HasEspm()) return std::nullopt;
  const auto& browser = world.GetEspm().GetBrowser();
  if (!read) Read(browser);
  std::optional<float> depth;
  const auto consider = [&](float level) {
    const float current = level - pos.z;
    if (current > 0.f && (!depth || current > *depth)) depth = current;
  };
  const auto place = browser.LookupById(cellOrWorld);
  if (!place.rec) return std::nullopt;
  if (place.rec->GetType() == "CELL") {
    const auto found = interiors.find(cellOrWorld);
    if (found != interiors.end()) consider(found->second);
  } else if (place.rec->GetType() == "WRLD") {
    if (std::abs(pos.x) < 100'000'000.f && std::abs(pos.y) < 100'000'000.f) {
      const auto found = exteriors.find({cellOrWorld,
        static_cast<int32_t>(std::floor(pos.x / kWaterCellSize)),
        static_cast<int32_t>(std::floor(pos.y / kWaterCellSize))});
      if (found != exteriors.end()) consider(found->second);
    }
  }
  const auto waters = placed.find(cellOrWorld);
  if (waters != placed.end()) {
    for (auto water : waters->second) {
      // Most water placements are static. Respect a saved or live change
      // (an enabled, disabled or repositioned pool) without loading a form.
      auto live = world.LookupFormByIdNoLoad(water.id);
      const auto ref = live ? live->AsObjectReference() : nullptr;
      if (ref) {
        if (ref->IsDisabled() || ref->IsDeleted() ||
            ref->GetCellOrWorld().ToFormId(world.espmFiles) != cellOrWorld) continue;
        water.pos = ref->GetPos();
        water.angles = ref->GetAngle() * kToRadians;
      } else if (const auto saved = world.FindDeferredChangeForm(water.id)) {
        if (saved->isDisabled || saved->isDeleted ||
            saved->worldOrCellDesc.ToFormId(world.espmFiles) != cellOrWorld) continue;
        water.pos = saved->position;
        water.angles = saved->angle * kToRadians;
      } else {
        const auto rec = browser.LookupById(water.id).rec;
        if (rec && rec->GetFlags() & kWaterInitiallyDisabledFlag) continue;
      }
      if (const auto level = water.SurfaceAt(pos)) consider(*level);
    }
  }
  return depth;
}
