// The whole days sp.setCalendarDaysPassed takes (Thornswood #4661), and the
// GameDaysPassed it writes beside them. CalendarDays.h has no game types, so
// this runs the same checks the platform runs.
#include "CalendarDays.h"
#include <cmath>
#include <cstdio>
#include <limits>

int failed = 0;
#define CHECK(x)                                                              \
  do {                                                                        \
    if (!(x)) {                                                               \
      ++failed;                                                               \
      std::printf("FAIL line %d: %s\n", __LINE__, #x);                        \
    }                                                                         \
  } while (0)

int main()
{
  // Days since the first Sundas Thornswood counts from (28 December 2025):
  // 7 December 2026 is day 344, a Morndas.
  CHECK(CalendarDays::IsValid(0));
  CHECK(CalendarDays::IsValid(344));
  CHECK(CalendarDays::IsValid(16777215));

  // Not a whole day, below zero, or more than a float keeps exactly.
  CHECK(!CalendarDays::IsValid(344.5));
  CHECK(!CalendarDays::IsValid(-1));
  CHECK(!CalendarDays::IsValid(16777216));
  CHECK(!CalendarDays::IsValid(std::numeric_limits<double>::quiet_NaN()));
  CHECK(!CalendarDays::IsValid(std::numeric_limits<double>::infinity()));

  // What Calendar::Update writes: the whole days plus the hour as a part of
  // a day, so its whole part, and the day of the week, are the days given.
  CHECK(CalendarDays::DaysPassedAt(344, 0) == 344.0f);
  CHECK(CalendarDays::DaysPassedAt(344, 12) == 344.5f);
  float lastMinute = CalendarDays::DaysPassedAt(344, 23.0 + 59.0 / 60.0);
  CHECK(std::floor(lastMinute) == 344.0f);
  CHECK(static_cast<int>(lastMinute) % 7 == 1);
  // Ten years on the hour still moves the value by the minute.
  float tenYears = CalendarDays::DaysPassedAt(3997, 12);
  CHECK(CalendarDays::DaysPassedAt(3997, 12 + 1.0 / 60.0) > tenYears);

  if (failed) {
    std::printf("%d failed\n", failed);
    return 1;
  }
  std::printf("calendar days: all passed\n");
  return 0;
}
