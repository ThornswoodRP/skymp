// The server's game clock (Thornswood #8449): the same date, hour and whole
// days the client's TimeService gives the game (skymp5-client
// test-game-year.js has the client's side of the same cases).
#include "GameClock.h"
#include <cmath>
#include <cstdio>

int failed = 0;
#define CHECK(x)                                                              \
  do {                                                                        \
    if (!(x)) {                                                               \
      ++failed;                                                               \
      std::printf("FAIL line %d: %s\n", __LINE__, #x);                        \
    }                                                                         \
  } while (0)

static int64_t Ms(int64_t unixSeconds)
{
  return unixSeconds * 1000;
}

int main()
{
  using namespace GameClock;

  // 2026-12-07T11:46:00Z, a Monday: the 7th of Evening Star, 4E 205, day 344.
  auto monday = AtUnixMs(Ms(1796643960));
  CHECK(monday.day == 7 && monday.month == 11 && monday.year == 205);
  CHECK(std::abs(monday.hour - (11 + 46 / 60.0)) < 1e-9);
  CHECK(std::floor(monday.daysPassed) == 344);
  CHECK(static_cast<int64_t>(monday.daysPassed) % 7 == 1); // Morndas
  CHECK(std::abs(monday.daysPassed - (344 + monday.hour / 24)) < 1e-9);

  // The Sundas the days are counted from is day 0.
  auto first = AtUnixMs(Ms(kFirstSundasUnixSeconds));
  CHECK(first.daysPassed == 0 && first.hour == 0);
  CHECK(first.day == 28 && first.month == 11 && first.year == 204);

  // 2026-10-26T15:46:00Z: the 26th of Frostfall, 4E 205.
  auto frostfall = AtUnixMs(Ms(1793029560));
  CHECK(frostfall.day == 26 && frostfall.month == 9 && frostfall.year == 205);

  // The year turns with the real year.
  auto lastMinute = AtUnixMs(Ms(1798761540)); // 2026-12-31T23:59:00Z
  CHECK(lastMinute.day == 31 && lastMinute.month == 11 &&
        lastMinute.year == 205);
  auto newYear = AtUnixMs(Ms(1798763400)); // 2027-01-01T00:30:00Z
  CHECK(newYear.day == 1 && newYear.month == 0 && newYear.year == 206);
  CHECK(static_cast<int64_t>(newYear.daysPassed) % 7 == 5); // Fredas

  // A leap day ten years on: Friday 29 February 2036.
  auto leap = AtUnixMs(Ms(2087942340)); // 2036-02-29T23:59:00Z
  CHECK(leap.day == 29 && leap.month == 1 && leap.year == 215);
  CHECK(static_cast<int64_t>(leap.daysPassed) % 7 == 5);

  // The same moment is the same game time, whenever the server started.
  CHECK(AtUnixMs(Ms(1796643960)).daysPassed == monday.daysPassed);

  // The calendar globals read the clock; any other id is not one of them.
  double v = -1;
  CHECK(GlobalValue(kGameDaysPassed, monday, v) && v == monday.daysPassed);
  CHECK(GlobalValue(kGameHour, monday, v) && v == monday.hour);
  CHECK(GlobalValue(kGameDay, monday, v) && v == 7);
  CHECK(GlobalValue(kGameMonth, monday, v) && v == 11);
  CHECK(GlobalValue(kGameYear, monday, v) && v == 205);
  CHECK(!GlobalValue(0x3a, monday, v)); // TimeScale
  CHECK(!GlobalValue(0x216a9, monday, v));

  // Rate changes affect the realm's game time, never the real anchor. Each
  // world clock is independent and a restored anchor gives the same answer.
  RealmClock firstWorld, secondWorld;
  const auto real = Ms(1796643960), game = real + 2 * 60 * 60 * 1000;
  RealmClock::Settings settings{ real, game, 20 };
  firstWorld.Set(settings);
  CHECK(firstWorld.AtRealMs(real) == game);
  CHECK(firstWorld.AtRealMs(real + 60000) == game + 1200000);
  CHECK(firstWorld.AtRealMs(real - 60000) == game);
  CHECK(secondWorld.AtRealMs(real + 60000) == real + 60000);
  secondWorld.Set(settings);
  CHECK(secondWorld.AtRealMs(real + 3600000) == firstWorld.AtRealMs(real + 3600000));
  CHECK(!RealmClock::Valid({ real, game, 0 }));
  CHECK(!RealmClock::Valid({ real, game, 61 }));
  CHECK(!RealmClock::Valid({ 0, game, 1 }));
  firstWorld.Set({});
  CHECK(firstWorld.AtRealMs(real) == real);

  if (failed) {
    std::printf("%d failed\n", failed);
    return 1;
  }
  std::printf("game clock: all passed\n");
  return 0;
}
