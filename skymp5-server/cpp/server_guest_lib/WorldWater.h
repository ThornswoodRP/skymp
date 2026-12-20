#pragma once

#include "NiPoint3.h"
#include <array>
#include <cstdint>
#include <map>
#include <optional>
#include <tuple>
#include <unordered_map>
#include <vector>

class WorldState;
namespace espm {
class CombineBrowser;
}

// The server's water surfaces are read from winning plugin records. Their
// depth is compared with the character's feet, not a client-reported flag.
class WorldWater
{
public:
  void Read(const espm::CombineBrowser& browser);
  std::optional<float> Depth(WorldState& world, uint32_t cellOrWorld,
                             const NiPoint3& pos);

  struct PlacedWater
  {
    uint32_t id = 0;
    NiPoint3 pos;
    NiPoint3 angles; // radians
    float scale = 1;
    std::array<float, 4> bounds; // min X, min Y, max X, max Y

    std::optional<float> SurfaceAt(const NiPoint3& point) const;
  };

  static constexpr float kSwimmingDepth = 70.f;

private:
  bool read = false;
  std::unordered_map<uint32_t, float> interiors;
  std::map<std::tuple<uint32_t, int32_t, int32_t>, float> exteriors;
  std::unordered_map<uint32_t, std::vector<PlacedWater>> placed;
};
