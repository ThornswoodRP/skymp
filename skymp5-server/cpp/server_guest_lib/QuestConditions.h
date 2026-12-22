#pragma once
#include "libespm/CTDA.h"
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

class MpActor;
class QuestGameObject;
class Quests;

// THORNSWOOD (Thornswood #8376, #8375). The conditions of a quest: a stage's
// log entries and an alias's Match Conditions, one tester for both.
//
// Setting a stage runs the fragment of every log entry of the stage whose
// conditions hold, in the record's order; an entry with no conditions always
// holds. Measured on Skyrim.esm, Update.esm and the three DLC masters: 172
// stages have more than one log entry, 114 of them with conditions, and 113
// stages in 53 quests have a fragment on an entry after one with no
// conditions, which a "first entry that holds" rule would never run (MQ304
// stage 5 has one entry for each dragon that may be dead). Before this the
// server ran entry 0's fragment only. An alias is filled with the first
// candidate its conditions hold for.
//
// The conditions are tested the game's way: OR binds the conditions it joins
// into one group and the groups are ANDed. Each function is answered from
// the server's own state and from what QuestAliasWorld reads of the plugins.
// A condition that asks about the player asks about the person whose script
// set the stage or started the quest. A condition the server can't answer
// (no such person, a function not answered here, a subject swapped with a
// target the quest has none of) leaves the answer unknown, with the reason:
// a log entry is not run and an alias is not filled, and the log says
// which condition and why.
class QuestConditions
{
public:
  explicit QuestConditions(Quests& quests);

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

  // What a condition run on its subject asks about: a reference or a
  // location, by form id; 0 for nothing.
  struct Subject
  {
    uint32_t id = 0;
    bool isLocation = false;
  };

  // Whether the server answers this condition function.
  static bool IsKnownFunction(uint16_t functionIndex);

  // The name of a condition function for the log, "condition function N"
  // for one not named here.
  static std::string FunctionName(uint16_t functionIndex);

  // The answer to a list of conditions. person is the person whose script
  // set the stage or started the quest, or null when nobody's did (the
  // world started the quest); a log entry's subject is that person.
  Answer Evaluate(QuestGameObject& quest,
                  const std::vector<espm::ConditionRecord>& conditions,
                  Subject subject, MpActor* person);

private:
  struct Value
  {
    std::optional<float> value;
    std::string why;
  };

  Answer EvaluateOne(QuestGameObject& quest,
                     const espm::ConditionRecord& condition, Subject subject,
                     MpActor* person);
  Value CallFunction(QuestGameObject& quest,
                     const espm::ConditionRecord& condition, Subject runsOn,
                     MpActor* person);

  Quests& quests;
};
