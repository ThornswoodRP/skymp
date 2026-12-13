#pragma once
#include <cmath>

// The whole days sp.setCalendarDaysPassed gives the game's Calendar
// (Thornswood #4661). Read from SkyrimSE.exe 1.6.1170: Calendar::Update
// (Address Library id 36291) writes the GameDaysPassed global every frame as
// the Calendar's own whole-day count (Calendar+0x3C, rawDaysPassed) plus
// GameHour / 24, and adds a day to that count only when its own hour runs
// past 24. The day of the week the wait menu and the map show
// (GetTimeDateString, id 36311; GetDayOfWeek, id 36306) is the whole part of
// GameDaysPassed modulo 7, Sundas first. A script's write of the global is
// gone the next frame, so the count is set on the Calendar itself.
//
// The count is a float in the game, so a whole day is kept exactly only
// below 2^24. No game types here, so misc/tests/calendar_days_test.cpp runs
// it without the game.
namespace CalendarDays {
constexpr double kWholeDaysLimit = 16777216.0; // 2^24

inline bool IsValid(double wholeDays)
{
  return std::isfinite(wholeDays) && wholeDays >= 0.0 &&
    wholeDays < kWholeDaysLimit && std::floor(wholeDays) == wholeDays;
}

// GameDaysPassed for these whole days at this hour, as Calendar::Update
// writes it, so a read in the same frame already has it.
inline float DaysPassedAt(double wholeDays, double hour)
{
  return static_cast<float>(wholeDays + hour / 24.0);
}
}
