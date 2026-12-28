// TEMPORARY Thornswood #10724: where a plugin's call into the game goes
#include <catch2/catch_all.hpp>

#include "NativeCallTimes.h"

TEST_CASE("Nothing is said before 30 seconds are over", "[NativeCallTimes]")
{
  NativeCallTimes times;
  REQUIRE(times.Line(5).empty());
  times.Add("Game", "getPlayer", { 1, 2, 3, 4, 5, 6, 0, 0 });
  REQUIRE(times.Line(NativeCallTimes::kEvery).empty());
}

TEST_CASE("A call's time is split into its four parts, dearest first, and the "
          "next line starts from nothing",
          "[NativeCallTimes]")
{
  constexpr int64_t ms = 1'000'000;
  NativeCallTimes times;
  times.Add("Game", "getPlayer",
            { ms, 2 * ms, 4 * ms, 7 * ms, 11 * ms, 16 * ms, 3, 20 });
  times.Add("Weather", "getCurrentWeather",
            { 20 * ms, 20 * ms, 21 * ms, 22 * ms, 23 * ms, 23 * ms, 3, 10 });
  REQUIRE(times.Line(ms + NativeCallTimes::kEvery) ==
          "[native] 2 calls in 30 s, ms: there 3.0, in the game 4.0, back "
          "5.0, the rest 6.0; longest 15.0; dearest (ms, of it in the game, "
          "calls): Game.getPlayer 15.0 3.0 1, Weather.getCurrentWeather 3.0 "
          "1.0 1; processors (number:share), plugins 3:100%, game 10:50% "
          "20:50%");
  REQUIRE(times.Line(100 * NativeCallTimes::kEvery).empty());
}
// END TEMPORARY Thornswood #10724
