#pragma once
#include "libespm/CTDA.h"
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <tuple>
#include <vector>

class MpActor;
class MpObjectReference;
class QuestGameObject;
class WorldState;

// THORNSWOOD (Thornswood #8376). The conditions of a quest stage's log
// entries.
//
// Setting a stage runs the fragment of every log entry of the stage whose
// conditions hold, in the record's order; an entry with no conditions always
// holds. Measured on Skyrim.esm, Update.esm and the three DLC masters: 172
// stages have more than one log entry, 114 of them with conditions, and 113
// stages in 53 quests have a fragment on an entry after one with no
// conditions, which a "first entry that holds" rule would never run (MQ304
// stage 5 has one entry for each dragon that may be dead). Before this the
// server ran entry 0's fragment only.
//
// The log entries of those masters use 18 condition functions, each answered
// here from the server's own state. Most ask about the quests, the globals
// or a quest's aliases; the rest ask about a reference, which is the
// person whose script set the stage where the game would ask about the
// player. A condition the server can't answer (no person set the stage, a
// function not listed here) leaves its entry's answer unknown: the entry is
// not run, and the log says which condition and why.
class QuestConditions
{
public:
  explicit QuestConditions(WorldState& worldState);

  struct Answer
  {
    enum class Kind
    {
      kHolds,
      kFails,
      kUnknown
    };
    Kind kind = Kind::kHolds;
    // Why the server can't tell, for kUnknown.
    std::string why;
  };

  // Whether the server answers this condition function.
  static bool IsKnownFunction(uint16_t functionIndex);

  // The answer to a log entry's conditions. subject is the person whose
  // script set the stage, or null when nobody's did (the world started the
  // quest).
  Answer Evaluate(QuestGameObject& quest,
                  const std::vector<espm::ConditionRecord>& conditions,
                  MpActor* subject);

private:
  struct Value
  {
    std::optional<float> value;
    std::string why;
  };

  Answer EvaluateOne(QuestGameObject& quest,
                     const espm::ConditionRecord& condition,
                     MpActor* subject);
  Value CallFunction(QuestGameObject& quest,
                     const espm::ConditionRecord& condition,
                     MpObjectReference* runsOn);

  // The location of the cell a reference is in now, or of the cell it is
  // placed in by its plugin, or 0.
  uint32_t CurrentLocation(MpObjectReference& ref);
  uint32_t EditorLocation(MpObjectReference& ref);
  // The cell record a reference is in now, or 0 (an exterior cell the
  // plugins have no record for).
  uint32_t CurrentCell(MpObjectReference& ref);
  uint32_t ExteriorCell(uint32_t worldId, float x, float y);
  uint32_t CellLocation(uint32_t cellId);
  // Whether location is ancestor or one of its child locations.
  bool IsOrIsIn(uint32_t location, uint32_t ancestor);

  WorldState& worldState;
  std::optional<std::map<std::tuple<uint32_t, int32_t, int32_t>, uint32_t>>
    exteriorCells;
};
