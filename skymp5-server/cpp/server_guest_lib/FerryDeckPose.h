#pragma once
#include "NiPoint3.h"
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

// An upright exterior deck uses Skyrim's clockwise yaw (+Y is forward).
// This computes an authoritative deck-relative passenger position without
// moving an actor, loading cells, or asking the client to supply the boat pose.
namespace FerryDeckPose {
inline bool ApprovedBase(std::string_view plugin, uint32_t id, std::string_view editorId)
{
  if (plugin == "Skyrim.esm") {
    return (id == 0x50368 && editorId == "ShipRowBoat01") ||
      (id == 0x97ed4 && editorId == "ShipLongBoat02");
  }
  return plugin == "Thornswood-Content.esp" &&
    ((id == 0x29010 && editorId == "ThornswoodFerryDeckSmall") ||
     (id == 0x29011 && editorId == "ThornswoodFerryDeckLarge"));
}
inline bool ValidMarker(std::string_view marker)
{
  if (marker.size() != 36) return false;
  for (std::size_t i = 0; i < marker.size(); ++i) {
    const bool separator = i == 8 || i == 13 || i == 18 || i == 23;
    const auto c = marker[i];
    if (separator ? c != '-' : !((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f')))
      return false;
  }
  return true;
}
inline bool ValidPosition(const NiPoint3& pos)
{
  // Leave a margin around the signed 16-bit exterior cell-grid limits.
  constexpr float limit = 32765.f * 4096.f;
  return std::isfinite(pos.x) && std::isfinite(pos.y) &&
    std::isfinite(pos.z) && std::abs(pos.x) < limit &&
    std::abs(pos.y) < limit && std::abs(pos.z) < limit;
}
inline bool ValidYaw(float yaw)
{
  return std::isfinite(yaw) && yaw >= 0.f && yaw < 360.f;
}
inline NiPoint3 Rotate(const NiPoint3& pos, float degrees)
{
  constexpr float radians = 3.14159265358979323846f / 180.f;
  const float sin = std::sin(degrees * radians);
  const float cos = std::cos(degrees * radians);
  return { pos.x * cos + pos.y * sin, -pos.x * sin + pos.y * cos, pos.z };
}
inline std::optional<NiPoint3> CarryPosition(const NiPoint3& rider,
  const NiPoint3& before, float beforeYaw, const NiPoint3& after,
  float afterYaw, const NiPoint3& minLocal, const NiPoint3& maxLocal)
{
  if (!ValidPosition(rider) || !ValidPosition(before) || !ValidPosition(after) ||
      !ValidYaw(beforeYaw) || !ValidYaw(afterYaw) ||
      !ValidPosition(minLocal) || !ValidPosition(maxLocal)) return std::nullopt;
  const auto local = Rotate(rider - before, -beforeYaw);
  for (std::size_t i = 0; i < 3; ++i) {
    if (!(minLocal[i] < maxLocal[i]) || local[i] < minLocal[i] ||
        local[i] > maxLocal[i]) return std::nullopt;
  }
  const auto result = after + Rotate(local, afterYaw);
  return ValidPosition(result) ? std::optional<NiPoint3>(result) : std::nullopt;
}
}
