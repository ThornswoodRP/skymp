#pragma once
#include "libespm/COBJ.h"
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

// Owner-thread snapshots. No ESP bytes are modified, and replacement is atomic.
struct RuntimeCrafting
{
  struct Recipe {
    bool enabled = true;
    std::vector<espm::COBJ::InputObject> inputs;
    uint32_t output = 0, count = 1, station = 0;
    std::optional<std::vector<uint32_t>> gates;
  };
  std::unordered_map<uint32_t, Recipe> recipes;
  uint64_t revision = 0;

  const Recipe* Find(uint32_t id) const {
    const auto it = recipes.find(id); return it == recipes.end() ? nullptr : &it->second;
  }
};
