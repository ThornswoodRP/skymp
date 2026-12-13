#pragma once
#include "FormDesc.h"
#include <cstdint>
#include <tuple>
#include <utility>
#include <vector>

// THORNSWOOD (Thornswood #8377). What the server keeps of a quest between
// restarts, saved as a change form of its own (MpChangeForm::QUST, keyed by
// the quest's own descriptor) in the same save storage as the world's
// references. Quests (Quests.h) writes it each time the quest's state
// changes and reads it back when the server loads its world, so a quest a
// script started is still running after a restart, at the stage it was at,
// with the stages it had done and what was in its aliases.
//
// What fills an alias is kept as a descriptor ("1b1f3:Skyrim.esm"), as the
// form's own key is, so a load order change does not move it.
//
// Lists, not a set and a map: a change form is moved into the save queue
// in a step that must not throw (WorldState's QueueChangeForm), and moving
// an optional that holds nothing yet constructs its value, which for MSVC's
// std::set and std::map allocates a sentinel and so may throw.
//
// Not kept: the variables of the quest's and its aliases' scripts and their
// update registrations, which the server keeps for no script object, a
// reference's included. A quest's scripts start fresh after a restart and
// get OnInit, as a reference's do.
struct QuestState
{
  bool running = false;
  bool completed = false;
  int32_t currentStage = 0;
  // Ascending, each stage once.
  std::vector<int32_t> stagesDone;
  // Alias id and what fills it, by ascending alias id. An empty alias is not
  // listed.
  std::vector<std::pair<int32_t, FormDesc>> aliasFills;

  auto ToTuple() const
  {
    return std::tie(running, completed, currentStage, stagesDone, aliasFills);
  }

  friend bool operator==(const QuestState& l, const QuestState& r)
  {
    return l.ToTuple() == r.ToTuple();
  }

  friend bool operator!=(const QuestState& l, const QuestState& r)
  {
    return !(l == r);
  }

  friend bool operator<(const QuestState& l, const QuestState& r)
  {
    return l.ToTuple() < r.ToTuple();
  }
};
