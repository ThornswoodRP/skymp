#pragma once
#include "FormDesc.h"
#include <cstdint>
#include <map>
#include <set>
#include <tuple>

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
// Not kept: the variables of the quest's and its aliases' scripts and their
// update registrations, which the server keeps for no script object, a
// reference's included. A quest's scripts start fresh after a restart and
// get OnInit, as a reference's do.
struct QuestState
{
  bool running = false;
  bool completed = false;
  int32_t currentStage = 0;
  std::set<int32_t> stagesDone;
  // Alias id to what fills it. An empty alias is not listed.
  std::map<int32_t, FormDesc> aliasFills;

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
