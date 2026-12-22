#pragma once
#include "ActorCombatValues.h"
#include "AttackTimings.h"
#include "MpActor.h"
#include "WorldState.h"
#include <catch2/catch_all.hpp>
#include <chrono>
#include <nlohmann/json.hpp>

// Thornswood #8986. A server NPC swings only an attack the attack timing
// table names (ActionListener::ServerNpcAttack). This times every attack of
// the actor's race, in the behaviour graph its race names for its sex: each
// `length` seconds long, one blow at `hit`, alike for every hand and at the
// clip's own speed. It replaces the whole table.
inline void TimeAttacksOf(MpActor& actor, float length = 1.f, float hit = 0.5f)
{
  auto& world = *actor.GetParent();
  const auto graph = ActorCombatValues::BehaviorGraph(actor);
  REQUIRE_FALSE(graph.empty());
  nlohmann::json events = nlohmann::json::object();
  for (const auto& attack :
       ActorCombatValues::RaceAttacks(world, actor.GetRaceId())) {
    if (!attack.event.empty()) {
      events[AttackTimings::Key(attack.event)][AttackTimings::kAnyHand] = {
        { "length", length },
        { "hits", nlohmann::json::array({ hit }) },
        { "speed", "clip" }
      };
    }
  }
  nlohmann::json table = nlohmann::json::object();
  table[graph] = events;
  world.attackTimings.Replace(table);
}

// The world's timer clock, moved by the test, and the timers due by then run
// (a server NPC's blow lands on one, at its hit frame). Puts the system clock
// and an empty timing table back when it goes.
struct TestTimerClock
{
  WorldState& world;
  std::chrono::system_clock::time_point now = std::chrono::system_clock::now();

  explicit TestTimerClock(WorldState& world_)
    : world(world_)
  {
    world.SetTimerClock([this] { return now; });
  }
  ~TestTimerClock()
  {
    world.SetTimerClock({});
    world.attackTimings.Replace(nlohmann::json::object());
  }
  void Advance(std::chrono::milliseconds by)
  {
    now += by;
    world.Tick();
  }
};
