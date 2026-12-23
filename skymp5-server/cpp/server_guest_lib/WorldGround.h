#pragma once
#include <cstdint>
#include <map>
#include <optional>
#include <tuple>
#include <unordered_map>

class NiPoint3;

namespace espm {
class CombineBrowser;
}

// THORNSWOOD (Thornswood #8935). The bottom of the world, as the plugins
// draw it: in an interior cell its lowest walkable point (navmesh), in a
// worldspace the lowest terrain of the exterior cell a position is in. A
// worldspace is read by its terrain: in Skyrim.esm (13 Dec 2026) 5601 of
// Tamriel's 11186 exterior cells with terrain have no navmesh, and in 1489
// of the 5585 that have one the lowest terrain is 128 units or more below
// it.
class WorldGround
{
public:
  // Reads the ground from the plugins: 1.5 s for Skyrim.esm alone, so the
  // server does it at start (ScampServer), not on its loop. A question
  // before it reads first.
  void Read(const espm::CombineBrowser& br);

  // Nothing when the plugins hold no ground for the place.
  std::optional<float> Lowest(const espm::CombineBrowser& br,
                              uint32_t cellOrWorld, const NiPoint3& pos);

private:
  bool read = false;
  std::unordered_map<uint32_t, float> interiors;
  std::map<std::tuple<uint32_t, int32_t, int32_t>, float> exteriors;
};
