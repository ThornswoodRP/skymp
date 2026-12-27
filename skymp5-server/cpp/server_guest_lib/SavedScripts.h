#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

// THORNSWOOD (Thornswood #8402). What the server keeps of a script object
// between restarts: the variables and the state of each of its scripts, and
// the update it waits on. Saved with the object that owns the
// scripts: a reference's change form (MpChangeForm::scripts), and a quest's
// for the quest's own scripts and for each of its aliases' (QuestState).
//
// A script object whose scripts were saved was started before, so after a
// restart its scripts take their saved values back and it gets no OnInit,
// as the game does with a script object read from a save.
//
// Lists of plain values, as QuestState is (Quest.h), so a change form holding
// them moves without throwing.

// One script of a script object.
struct SavedScript
{
  // The script's name, as its object's record names it.
  std::string name;
  // The state the script is in, "" for the empty state.
  std::string state;
  // Each variable the script holds, by name, ascending: a property's is
  // "::Name_var", and one a script it extends holds under a name that is
  // already here is "name@script". The value is JSON text
  // (ScriptVariablesHolder.cpp, EncodeScriptValue): a form, a quest and an
  // alias are kept by descriptor, so a load order change does not move them.
  std::vector<std::pair<std::string, std::string>> variables;

  auto ToTuple() const { return std::tie(name, state, variables); }

  friend bool operator==(const SavedScript& l, const SavedScript& r)
  {
    return l.ToTuple() == r.ToTuple();
  }

  friend bool operator!=(const SavedScript& l, const SavedScript& r)
  {
    return !(l == r);
  }

  friend bool operator<(const SavedScript& l, const SavedScript& r)
  {
    return l.ToTuple() < r.ToTuple();
  }
};

// The scripts of one script object.
struct SavedScripts
{
  // By name, ascending.
  std::vector<SavedScript> scripts;
  // When the single update the object waits on (RegisterForSingleUpdate) is
  // due on the world's timer clock (WorldState::GetTimerNow), in
  // milliseconds since the Unix epoch, or 0 when it waits on none.
  // A time that passed while the server was down is due at once.
  int64_t updateDue = 0;
  // THORNSWOOD (Thornswood #9664). For an update that repeats
  // (RegisterForUpdate), the milliseconds between one and the next, and
  // updateDue is then when the first of them was due: each comes a whole
  // number of these after it, so nothing is saved again as they come. 0 for a
  // single update.
  int64_t updateInterval = 0;

  bool IsEmpty() const noexcept { return scripts.empty() && !updateDue; }

  // The saved script with this name, or null.
  const SavedScript* Find(const std::string& name) const;

  auto ToTuple() const { return std::tie(scripts, updateDue, updateInterval); }

  // The seconds a script gives for an update, in milliseconds. One that
  // repeats comes at most once a millisecond of the world's clock, so none
  // waits for no time at all.
  static int64_t UpdateMs(double seconds, bool repeats)
  {
    const double ms = std::round(seconds * 1000.0);
    const int64_t least = repeats ? 1 : 0;
    // A script may ask for longer than a clock can hold; NaN too.
    constexpr double kMost = 1e15;
    return ms >= static_cast<double>(least)
      ? static_cast<int64_t>(std::min(ms, kMost))
      : least;
  }

  // When the update waited on comes next, as seen from now: updateDue, or for
  // one that repeats the first of its times after now.
  static int64_t NextUpdate(int64_t updateDue, int64_t updateInterval,
                            int64_t now)
  {
    if (!updateInterval || updateDue > now) {
      return updateDue;
    }
    return updateDue +
      ((now - updateDue) / updateInterval + 1) * updateInterval;
  }

  friend bool operator==(const SavedScripts& l, const SavedScripts& r)
  {
    return l.ToTuple() == r.ToTuple();
  }

  friend bool operator!=(const SavedScripts& l, const SavedScripts& r)
  {
    return !(l == r);
  }

  friend bool operator<(const SavedScripts& l, const SavedScripts& r)
  {
    return l.ToTuple() < r.ToTuple();
  }
};
