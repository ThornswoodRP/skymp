#pragma once
#include <cstdint>
#include <optional>
#include <unordered_map>

class WorldState;

// THORNSWOOD (Thornswood #8376). The game's global variables on the server:
// one value for each GLOB record, which starts at the record's value, which
// scripts change with GlobalVariable.SetValue and which conditions read
// (GetGlobalValue, and a condition compared with a global). Before this the
// server had no GlobalVariable natives at all, so a script's SetValue went
// nowhere and nothing could read a global. The values are not saved: a
// restart starts from the records again, as the quests' stages do
// (Thornswood #8377).
class GlobalVariables
{
public:
  explicit GlobalVariables(WorldState& worldState);

  // The global's value now, or nullopt when the id is not a global's. The
  // calendar globals (GameYear, GameMonth, GameDay, GameHour, GameDaysPassed)
  // are the game clock's now (GameClock.h, Thornswood #8449).
  std::optional<float> Get(uint32_t globalId);

  // False when the id is not a global's, or is a calendar global's, which
  // only the clock moves.
  bool Set(uint32_t globalId, float value);

private:
  std::optional<float> RecordValue(uint32_t globalId) const;

  WorldState& worldState;
  std::unordered_map<uint32_t, float> values;
};
