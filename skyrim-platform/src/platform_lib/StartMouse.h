#pragma once
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>

// Thornswood #7763. DirectInput can return a keyboard, a custom mouse
// layout or a successful read that must be withheld while out of focus.
// None of those can take the first click away from the window.
namespace StartMouse {
constexpr size_t kButtonsAt = 12;
constexpr size_t kShort = kButtonsAt + 4;
constexpr size_t kLong = kButtonsAt + 8;

// Exactly the same first call and one retry with and without a trace. The
// caller spends a trace slot before entering here. Once those run out even
// a lost device costs no clock reads.
template <class Sample, class Lost, class Acquire, class Now>
auto Poll(bool trace, Sample sample, Lost lost, Acquire acquire, Now now)
{
  using Result = decltype(sample());
  struct PollResult
  {
    Result first{}, acquired{}, result{};
    long long readUs = 0, acquireUs = 0, retryUs = 0;
    bool retried = false;
  } poll;
  const auto start = trace ? now() : 0;
  poll.first = poll.result = sample();
  const auto afterRead = trace ? now() : 0;
  poll.readUs = afterRead - start;
  if (lost(poll.first)) {
    poll.retried = true;
    poll.acquired = acquire();
    const auto afterAcquire = trace ? now() : 0;
    poll.acquireUs = afterAcquire - afterRead;
    poll.result = sample();
    if (trace)
      poll.retryUs = now() - afterAcquire;
  }
  return poll;
}

// DIMOUSESTATE and DIMOUSESTATE2 share the three axes. Test the actual
// format set on the device, including the offsets of optional objects.
template <class Matches>
size_t Layout(size_t bytes, size_t objects, Matches matches)
{
  if (bytes != kShort && bytes != kLong)
    return 0;
  if (objects != 3 + bytes - kButtonsAt)
    return 0;
  for (size_t i = 0; i < objects; ++i) {
    const size_t at = i < 3 ? 4 * i : kButtonsAt + i - 3;
    if (!matches(i, at))
      return 0;
  }
  return bytes;
}

// Work on a private, aligned copy. Even a legacy four-button read must
// never be interpreted as an eight-button object in the caller's memory.
struct State
{
  int32_t x, y, wheel;
  uint8_t buttons[8];

  void HideButtons()
  {
    for (auto& button : buttons)
      button &= 0x7f;
  }
};
static_assert(offsetof(State, buttons) == kButtonsAt);
static_assert(sizeof(State) == kLong);

class Read
{
public:
  Read(bool mouse, bool success, size_t layout, void* data, size_t size)
    : buffer(data)
  {
    if (mouse && success && data && layout == size &&
        (size == kShort || size == kLong)) {
      bytes = size;
      std::memcpy(&state, data, bytes);
    }
  }

  bool HasState() const { return bytes != 0; }
  bool Usable(bool foreground) const { return HasState() && foreground; }

  void WriteBack() const
  {
    if (bytes)
      std::memcpy(buffer, &state, bytes);
  }

  State state{};

private:
  void* buffer;
  size_t bytes = 0;
};

// The hook holds the same lock for a window message and a device read.
// The pressed bits survive the switch, including a held left button.
class Source
{
public:
  // WM_ACTIVATEAPP can arrive inside a device or UI call. Only post the
  // loss here. Returning to the application cannot erase an unseen loss.
  void Deactivate() { deactivated = true; }
  bool PendingLoss() const { return deactivated.load(); }

  bool Window() const { return !device; }
  bool Take(const Read& read, bool foreground)
  {
    if (!read.Usable(foreground))
      return false;
    if (resync) {
      // A button first seen down on returning may have been pressed in
      // another application. Preserve a new down already sent by the window.
      for (size_t i = 0; i < held.size(); ++i)
        suppressed[i] = !held[i] && (read.state.buttons[i] & 0x80) != 0;
      resync = false;
    }
    if (device)
      return false;
    device = true;
    return true;
  }

  // Losing an exclusive device is cancellation, never a click at the
  // last on-page position. A press held through Alt-Tab must first come
  // up before another down can be delivered to the page.
  bool ObserveFocus(bool foreground)
  {
    // A failed or withheld device read cannot cancel a window press on
    // its own. Actual application deactivation applies to both sources.
    if (!deactivated.exchange(false) && (foreground || !device))
      return false;
    resync = true;
    bool cancelled = false;
    for (size_t i = 0; i < held.size(); ++i) {
      if (held[i]) {
        held[i] = false;
        suppressed[i] = device;
        cancelled = true;
      }
    }
    return cancelled;
  }

  bool Changed(size_t button, bool down)
  {
    if (button >= held.size())
      return false;
    if (suppressed[button]) {
      suppressed[button] = down;
      return false;
    }
    if (held[button] == down)
      return false;
    held[button] = down;
    return true;
  }

private:
  std::atomic<bool> deactivated{ false };
  bool resync = false;
  bool device = false;
  std::array<bool, 3> held{}, suppressed{};
};
}
