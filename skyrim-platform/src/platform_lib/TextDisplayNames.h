#pragma once

#include <cstring>
#include <optional>
#include <string>

/*
  THORNSWOOD PATCH. Two items of one record with different names stay two
  items (Thornswood #7169).

  Thornswood names its keys and deeds per property: one record, a different
  name on each, carried in the item's ExtraTextDisplayData. When an item goes
  into a pack the game folds its extra list into one already held when every
  extra in the two compares equal, each extra by its IsNotEqual. The health,
  enchantment, charge, soul, poison, count and ownership extras compare what
  they hold. ExtraTextDisplayData does not: it keeps BSExtraData's own
  IsNotEqual, which answers "equal" for any two (CommonLib lists no override
  for it, and lists one for each of the others). So the second deed went into
  the first one's list and its name was gone. Measured in the real game on
  29 Nov 2026 (Dev build-1.3.152): two adds of the deed record named "Deed to
  Test A" and "Deed to Test B" left one list of count 2 and one row, "Deed to
  Test A (2)".

  TellApart is the comparison ItemNameStackHook.cpp puts in that IsNotEqual.
  A name somebody set (the game's kCustomName, which SetName writes) tells
  two items apart from a different name or from no set name. Two names that
  come from quests and messages are left to the game's own comparison.
*/
namespace TextDisplayNames {
struct Name
{
  bool custom = false;
  const char* text = nullptr;
};

// A drop selects the name the server put on this stack. The game can
// append its own quality label after customNameLength on tempered pieces.
// Preserve names that end in parentheses, including numbered books (#4566).
inline std::optional<std::string> DropName(const Name& name, size_t length,
                                           bool tempered)
{
  if (!name.custom) {
    return std::nullopt;
  }
  std::string label = name.text ? name.text : "";
  if (tempered && length && length < label.size() &&
      label.compare(length, 2, " (") == 0 && label.back() == ')') {
    label.resize(length);
  }
  return label;
}

inline bool TellApart(const Name& a, const Name& b)
{
  if (!a.custom && !b.custom) {
    return false;
  }
  if (a.custom != b.custom) {
    return true;
  }
  return std::strcmp(a.text ? a.text : "", b.text ? b.text : "") != 0;
}
}
