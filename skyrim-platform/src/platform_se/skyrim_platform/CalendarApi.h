#pragma once

#include "NapiHelper.h"

// sp.setCalendarDaysPassed(wholeDays) (Thornswood #4661): sets the whole days
// the game's Calendar counts, which the day of the week is taken from.
// CalendarDays.h says why this is the Calendar and not the GameDaysPassed
// global. Called from update, on the game's thread, where Calendar::Update
// runs too.
namespace CalendarApi {
Napi::Value SetCalendarDaysPassed(const Napi::CallbackInfo& info);

inline void Register(Napi::Env env, Napi::Object& exports)
{
  exports.Set("setCalendarDaysPassed",
              Napi::Function::New(
                env, NapiHelper::WrapCppExceptions(SetCalendarDaysPassed)));
}
}
