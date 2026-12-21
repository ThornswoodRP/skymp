#pragma once
#include "HookPattern.h"
#include <cstdint>
#include <optional>
#include <string>

// Which events a hook script or a hook handler is for: an id range and an
// event name pattern, each optional (Thornswood #9057). Plain C++, so the
// game threads can read it without the script engine.
struct HookFilter
{
  std::optional<double> minSelfId;
  std::optional<double> maxSelfId;
  std::optional<HookPattern> pattern;

  bool Matches(uint32_t selfId, const std::string& eventName) const;
};
