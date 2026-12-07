#include "CalendarApi.h"
#include "CalendarDays.h"
#include "InvalidArgumentException.h"
#include "NullPointerException.h"

Napi::Value CalendarApi::SetCalendarDaysPassed(const Napi::CallbackInfo& info)
{
  auto wholeDays = NapiHelper::ExtractDouble(info[0], "wholeDays");
  if (!CalendarDays::IsValid(wholeDays))
    throw InvalidArgumentException("wholeDays", wholeDays);

  auto calendar = RE::Calendar::GetSingleton();
  if (!calendar)
    throw NullPointerException("calendar");
  if (!calendar->gameDaysPassed)
    throw NullPointerException("gameDaysPassed");

  calendar->rawDaysPassed = static_cast<float>(wholeDays);
  calendar->gameDaysPassed->value =
    CalendarDays::DaysPassedAt(wholeDays, calendar->GetHour());
  return info.Env().Undefined();
}
