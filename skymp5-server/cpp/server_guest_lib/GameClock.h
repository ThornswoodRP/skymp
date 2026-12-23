#pragma once
#include <chrono>
#include <cstdint>
#include <stdexcept>

// THORNSWOOD (Thornswood #8449). The server's game clock, the same one the
// client's TimeService sets the game's calendar from: today's date in UTC,
// 4E 205 in 2026 and one Fourth Era year for each real year (#8043), and the
// whole days counted from the Sundas of 28 December 2025, so that their
// whole part modulo 7 is the real day of the week, Sundas first (#4661).
// Utility.GetCurrentGameTime and the calendar globals (GameYear, GameMonth,
// GameDay, GameHour, GameDaysPassed) all read it, so a game time a script
// keeps means the same after a restart, and the same as on the clients.
//
// Before this, GetCurrentGameTime counted from
// floor<std::chrono::years>(now) taken when the server started (an average
// year of 365.2425 days, so not 1 January, and started again at every
// restart), and the calendar globals kept their records' values for ever.
//
// No game types here, so misc/tests/game_clock_test.cpp runs it alone.
namespace GameClock {

// 2025-12-28T00:00:00Z, a Sunday.
constexpr int64_t kFirstSundasUnixSeconds = 1766880000;
constexpr int64_t kFourthEraYearIn2026 = 205;
constexpr int64_t kMsPerDay = 24LL * 60 * 60 * 1000;

// Skyrim.esm's calendar globals.
constexpr uint32_t kGameYear = 0x35;
constexpr uint32_t kGameMonth = 0x36;
constexpr uint32_t kGameDay = 0x37;
constexpr uint32_t kGameHour = 0x38;
constexpr uint32_t kGameDaysPassed = 0x39;

struct Calendar
{
  double daysPassed = 0; // whole days since 28 December 2025, and the hour
  double hour = 0;       // 0 to under 24
  int day = 1;           // 1 to 31
  int month = 0;         // 0 Morning Star to 11 Evening Star
  int64_t year = 0;      // Fourth Era
};

inline int64_t FloorDiv(int64_t a, int64_t b)
{
  int64_t q = a / b;
  return (a % b != 0 && ((a < 0) != (b < 0))) ? q - 1 : q;
}

inline Calendar AtUnixMs(int64_t unixMs)
{
  Calendar c;
  const int64_t sinceSundasMs = unixMs - kFirstSundasUnixSeconds * 1000;
  c.daysPassed = static_cast<double>(sinceSundasMs) / kMsPerDay;

  const int64_t unixDays = FloorDiv(unixMs, kMsPerDay);
  c.hour = static_cast<double>(unixMs - unixDays * kMsPerDay) / 3600000.0;

  // Days since 1970-01-01 to a civil date (Howard Hinnant's days_from_civil
  // turned round), so no calendar library is needed.
  const int64_t z = unixDays + 719468;
  const int64_t era = FloorDiv(z, 146097);
  const int64_t doe = z - era * 146097;
  const int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
  const int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
  const int64_t mp = (5 * doy + 2) / 153;
  const int64_t d = doy - (153 * mp + 2) / 5 + 1;
  const int64_t m = mp < 10 ? mp + 3 : mp - 9;
  const int64_t y = yoe + era * 400 + (m <= 2 ? 1 : 0);

  c.day = static_cast<int>(d);
  c.month = static_cast<int>(m - 1);
  c.year = y - 2026 + kFourthEraYearIn2026;
  return c;
}

inline Calendar At(std::chrono::system_clock::time_point t)
{
  return AtUnixMs(
    std::chrono::duration_cast<std::chrono::milliseconds>(t.time_since_epoch())
      .count());
}

inline Calendar Now()
{
  return At(std::chrono::system_clock::now());
}

// Realm clock anchors are explicit and durable in the gamemode's private store.
// Elapsed real-time systems continue using their own steady/system clocks.
class RealmClock
{
public:
  struct Settings
  {
    int64_t realMs = 0;
    int64_t gameMs = 0;
    uint32_t rate = 1;
  };

  // Both clocks are milliseconds since the Unix epoch. The bound permits
  // centuries of normal operation while keeping arithmetic and JS exact.
  static constexpr int64_t kMaxAnchorMs = 100000000000000LL;
  static bool Valid(const Settings& s)
  {
    return s.realMs >= 0 && s.realMs <= kMaxAnchorMs && s.gameMs >= 0 &&
      s.gameMs <= kMaxAnchorMs && s.rate >= 1 && s.rate <= 60 &&
      (s.realMs != 0 || (s.gameMs == 0 && s.rate == 1));
  }

  void Set(const Settings& settings)
  {
    if (!Valid(settings)) throw std::invalid_argument("Invalid realm clock settings");
    settings_ = settings;
  }

  const Settings& Get() const { return settings_; }

  static int64_t RealNowMs()
  {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
      std::chrono::system_clock::now().time_since_epoch()).count();
  }

  int64_t AtRealMs(int64_t realMs) const
  {
    if (settings_.realMs == 0) return realMs;
    const auto elapsed = realMs >= settings_.realMs ? realMs - settings_.realMs : 0;
    return settings_.gameMs + elapsed * settings_.rate;
  }

  int64_t UnixMsNow() const { return AtRealMs(RealNowMs()); }
  Calendar Now() const { return AtUnixMs(UnixMsNow()); }

private:
  Settings settings_;
};

// The value of a calendar global now, or false when the id is not one.
inline bool GlobalValue(uint32_t globalId, const Calendar& c, double& out)
{
  switch (globalId) {
    case kGameYear:
      out = static_cast<double>(c.year);
      return true;
    case kGameMonth:
      out = c.month;
      return true;
    case kGameDay:
      out = c.day;
      return true;
    case kGameHour:
      out = c.hour;
      return true;
    case kGameDaysPassed:
      out = c.daysPassed;
      return true;
  }
  return false;
}
}
