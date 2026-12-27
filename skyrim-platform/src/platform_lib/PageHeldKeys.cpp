#include "PageHeldKeys.h"

bool PageHeldKeys::Change(uint32_t code, bool down, bool focused, int64_t now)
{
  const bool known = code < held.size();

  if (focused) {
    if (known) {
      held[code] = down;
      downAt[code] = down ? now : 0;
      repeatedAt[code] = 0;
    }
    return true;
  }

  // Only a key up for a key the page holds.
  if (!known || down || !held[code])
    return false;
  held[code] = false;
  downAt[code] = 0;
  repeatedAt[code] = 0;
  return true;
}

bool PageHeldKeys::Repeats(uint32_t code, bool focused, int64_t now,
                           int64_t delay, int64_t every)
{
  if (!focused || code >= held.size() || !held[code] ||
      now - downAt[code] <= delay)
    return false;
  if (!repeatedAt[code]) {
    repeatedAt[code] = now;
    return true;
  }
  if (now - repeatedAt[code] < every)
    return false;
  // On the beat, so the rate does not fall with the frame's length; a read
  // that comes more than a beat late does not make up for the ones between.
  repeatedAt[code] += every;
  if (now - repeatedAt[code] >= every)
    repeatedAt[code] = now;
  return true;
}

bool PageHeldKeys::PageHolds(uint32_t code) const
{
  return code < held.size() && held[code];
}

size_t PageHeldKeys::HeldCount() const
{
  size_t n = 0;
  for (bool h : held)
    n += h ? 1 : 0;
  return n;
}
