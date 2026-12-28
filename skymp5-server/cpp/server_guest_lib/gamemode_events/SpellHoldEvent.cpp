#include "SpellHoldEvent.h"

#include <cmath>
#include <fmt/format.h>

namespace {
// A day: a spell's own time is a uint32 of seconds, and the timer counts in
// milliseconds.
constexpr float kLongest = 86400.f;

bool IsTime(float seconds)
{
  return std::isfinite(seconds) && seconds >= 0.f && seconds <= kLongest;
}
}

SpellHoldEvent::SpellHoldEvent(uint32_t targetId_, uint32_t causerId_,
                               SpellHolds::Kind kind_, float seconds_,
                               uint32_t sourceId_)
  : targetId(targetId_)
  , causerId(causerId_)
  , kind(kind_)
  , seconds(IsTime(seconds_) ? seconds_ : 0.f)
  , sourceId(sourceId_)
{
}

const char* SpellHoldEvent::GetName() const
{
  return "onSpellHold";
}

std::string SpellHoldEvent::GetArgumentsJsonArray() const
{
  return fmt::format("[{},{},\"{}\",{},{}]", targetId, causerId,
                     SpellHolds::NameOf(kind), seconds, sourceId);
}

uint32_t SpellHoldEvent::GetTargetId() const noexcept
{
  return targetId;
}

float SpellHoldEvent::GetSeconds() const noexcept
{
  return seconds;
}

bool SpellHoldEvent::SetSeconds(float seconds_)
{
  if (!IsTime(seconds_)) {
    return false;
  }
  seconds = seconds_;
  return true;
}
