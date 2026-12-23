#pragma once

/*
  THORNSWOOD PATCH (Thornswood #8967): counting the game's draw groups, to
  find what fills them.

  Skyrim 1.6.1170 keeps ONE static table of 512 draw groups (id 415278, 0x200
  entries of 0x28 bytes, made by id 10700). A BSShaderAccumulator starts a
  group for every BSOrderedNode the culling handed it (its vtable +0x140, id
  106602 -> 107670), taking the next slot with a lock xadd on the count at id
  415271 and no check that the table is full; its finish (106585) draws and
  pops them all, so the 512 are one pass's worth. On 13 Dec 2026 the pass that
  draws the scene from above for falling snow (Precipitation, id 26175) asked
  for slot 512 in Chillwind Depths and the game read past the table.

  This is only the bookkeeping, kept apart from the game so it can be tested:
  which owner took each slot of the current pass, and when a pass is worth a
  line in the log. skyrim_platform/DrawGroupTrace.cpp hooks the group start
  and names the owners. It changes nothing in the game and is taken out once
  the cause is fixed.
*/

#include <algorithm>
#include <array>
#include <cstdint>
#include <utility>
#include <vector>

namespace DrawGroupCount {

// The game's table.
constexpr std::uint32_t kTableSize = 512;

// When a pass reaches these many groups it is written down: half the table,
// seven eighths, the last slot, and the first slot past the end (the game
// reads past its table right after that line).
enum class Report
{
  None,
  Half,
  Near,
  Last,
  Past
};

// `index` is the game's count before the group takes its slot: 0 is the first
// group of a pass.
constexpr Report Due(std::uint32_t index)
{
  if (index == kTableSize / 2 - 1)
    return Report::Half;
  if (index == kTableSize / 8 * 7 - 1)
    return Report::Near;
  if (index == kTableSize - 1)
    return Report::Last;
  if (index == kTableSize)
    return Report::Past;
  return Report::None;
}

constexpr const char* Name(Report r)
{
  switch (r) {
    case Report::Half:
      return "half the table";
    case Report::Near:
      return "seven eighths of the table";
    case Report::Last:
      return "the last slot of the table";
    case Report::Past:
      return "past the end of the table";
    default:
      return "";
  }
}

// Who took each slot of the pass under way. A slot is written when a group
// takes it, so a new pass simply writes over the last one from slot 0.
class Slots
{
public:
  // Slots past the game's table are kept too, a few, so the pass that runs
  // out is counted whole up to where it stops.
  static constexpr std::uint32_t kKept = kTableSize + 64;

  // Owner 0 stands for a group this trace did not see start: one of an
  // accumulator of another class, which takes slots from the same table.
  static constexpr std::uint64_t kUnseen = 0;

  void Take(std::uint32_t index, std::uint64_t owner)
  {
    for (std::uint32_t i = next; i < index && i < kKept; ++i)
      owners[i] = kUnseen;
    if (index < kKept)
      owners[index] = owner;
    next = index + 1;
  }

  // The owners of slots [0, upTo], most groups first; ties by owner, so the
  // order is the same every time.
  std::vector<std::pair<std::uint64_t, std::uint32_t>> Top(std::uint32_t upTo,
                                                           std::size_t n) const
  {
    std::vector<std::pair<std::uint64_t, std::uint32_t>> counts;
    const std::uint32_t end = std::min<std::uint32_t>(upTo + 1, kKept);
    for (std::uint32_t i = 0; i < end; ++i) {
      auto it = std::find_if(counts.begin(), counts.end(), [&](const auto& c) {
        return c.first == owners[i];
      });
      if (it == counts.end())
        counts.emplace_back(owners[i], 1u);
      else
        ++it->second;
    }
    std::sort(counts.begin(), counts.end(), [](const auto& a, const auto& b) {
      return a.second != b.second ? a.second > b.second : a.first < b.first;
    });
    if (counts.size() > n)
      counts.resize(n);
    return counts;
  }

  // How many different owners took slots [0, upTo].
  std::size_t Owners(std::uint32_t upTo) const
  {
    return Top(upTo, static_cast<std::size_t>(-1)).size();
  }

private:
  std::array<std::uint64_t, kKept> owners{};
  std::uint32_t next = 0;
};
}
