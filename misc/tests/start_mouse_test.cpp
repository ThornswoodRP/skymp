#include "StartMouse.h"
#include <array>
#include <cstdio>

// Thornswood #7763. No Windows, game or browser needed. Exercise the same
// state, layout and source selection as the DirectInput hook in both builds.
namespace {
int failures = 0;
void Check(bool result, const char* what)
{
  if (!result) {
    std::fprintf(stderr, "FAIL: %s\n", what);
    ++failures;
  }
}

void Layouts()
{
  // The offsets in the Windows SDK's c_dfDIMouse and c_dfDIMouse2.
  std::array<size_t, 11> offsets{ 0, 4, 8, 12, 13, 14, 15, 16, 17, 18, 19 };
  auto matches = [&](size_t index, size_t at) {
    return index < offsets.size() && offsets[index] == at;
  };
  Check(StartMouse::Layout(16, 7, matches) == 16, "four buttons");
  Check(StartMouse::Layout(20, 11, matches) == 20, "eight buttons");
  Check(!StartMouse::Layout(16, 11, matches), "mismatched object count");
  Check(!StartMouse::Layout(20, 7, matches), "missing button objects");
  Check(!StartMouse::Layout(256, 256, matches), "keyboard");
  offsets[2] = 12;
  Check(!StartMouse::Layout(16, 7, matches), "wheel in button slot");
  offsets[2] = 8;
  offsets[9] = 17;
  Check(!StartMouse::Layout(20, 11, matches), "overlapping buttons");
}

void Packets(size_t bytes)
{
  // An unaligned read with a guard byte in front and every byte after it
  // guarded. A cast to DIMOUSESTATE2 used to mask four bytes past the end
  // of a DIMOUSESTATE.
  std::array<uint8_t, 24> raw{};
  raw.fill(0xff);
  auto* data = raw.data() + 1;
  const int32_t axes[] = { 100, -45, 120 };
  std::memcpy(data, axes, sizeof(axes));
  const auto original = raw;
  StartMouse::Read read(true, true, bytes, data, bytes);
  Check(read.Usable(true), "foreground read");
  Check(!read.Usable(false), "background read");
  Check(read.state.x == 100 && read.state.y == -45 && read.state.wheel == 120,
        "signed motion and wheel");
  Check(read.state.buttons[0] == 0xff, "first button intact");
  Check(read.state.buttons[7] == (bytes == 20 ? 0xff : 0),
        "no byte read past the buffer");
  read.state.HideButtons();
  read.WriteBack();
  for (size_t i = 0; i < raw.size(); ++i) {
    const bool button = i >= 13 && i < bytes + 1;
    Check(raw[i] == (button ? 0x7f : original[i]),
          "only supplied button high bits are cleared");
  }
}

void Handover()
{
  StartMouse::Source source;
  std::array<uint8_t, 256> raw{};
  raw.fill(0x80);
  const auto before = raw;
  auto* data = raw.data();
  Check(source.Window(), "window owns the first press");
  Check(source.Changed(0, true), "window sent left down");
  Check(!source.ObserveFocus(false), "lost mouse does not cancel a window press");
  for (auto bad : { StartMouse::Read(false, true, 16, data, 16),
                    StartMouse::Read(false, true, 0, data, 256),
                    StartMouse::Read(true, false, 16, data, 16),
                    StartMouse::Read(true, true, 16, nullptr, 16),
                    StartMouse::Read(true, true, 0, data, 16),
                    StartMouse::Read(true, true, 16, data, 15),
                    StartMouse::Read(true, true, 20, data, 16),
                    StartMouse::Read(true, true, 16, data, 20),
                    StartMouse::Read(true, true, 19, data, 19),
                    StartMouse::Read(true, true, 32, data, 32) }) {
    Check(!bad.HasState(), "invalid packet cannot become a click");
    Check(!source.Take(bad, true), "invalid poll cannot take ownership");
    bad.state.HideButtons();
    bad.WriteBack();
    Check(raw == before, "invalid buffer is untouched");
  }
  StartMouse::Read valid(true, true, 20, data, 20);
  Check(!source.Take(valid, false), "zeroed poll does not take ownership");
  Check(source.Window(), "window still accepts input");
  Check(!source.Changed(0, true), "held button survives rejected reads");
  Check(source.Changed(1, true) && source.Changed(1, false),
        "window can still click the other button");
  Check(source.Take(valid, true), "first usable poll takes ownership");
  Check(!source.Window(), "no duplicate window input");
  Check(!source.Changed(0, (valid.state.buttons[0] & 0x80) != 0),
        "no second left down at handover");
  Check(source.Changed(0, false) && !source.Changed(0, false),
        "one left up on the device");
  Check(source.Changed(0, true) && source.Changed(2, true),
        "two buttons held before a failed reacquire");
  Check(source.ObserveFocus(false) && !source.ObserveFocus(false),
        "one cancellation even when the mouse fails multiple reads");
  Check(!source.Take(valid, true), "reacquire keeps the same source");
  Check(!source.Changed(0, true) && !source.Changed(2, true),
        "focus return cannot repeat a held press");
  Check(!source.Changed(0, false) && source.Changed(0, true),
        "an up at reacquire is ignored but the next press works");
  Check(!source.Changed(1, true) && !source.Changed(1, false) &&
          source.Changed(1, true) && !source.Changed(2, true),
        "a new hold from outside also needs to come up first");
  Check(!source.Take(valid, false) && !source.Take(valid, true) &&
          !source.Window(),
        "focus loss and return do not switch sources again");
  Check(!source.Changed(3, true), "side buttons are not page clicks");
}

void AltTab()
{
  StartMouse::State up{}, down{};
  down.buttons[0] = 0x80;
  const StartMouse::Read released(true, true, 20, &up, 20);
  const StartMouse::Read pressed(true, true, 20, &down, 20);
  const StartMouse::Read failed(true, false, 20, &down, 20);
  for (bool firstRead : { false, true }) {
    StartMouse::Source source;
    if (!firstRead)
      Check(source.Take(pressed, true), "device already owns the press");
    Check(source.Changed(0, true), "a genuine first press is delivered");
    source.Deactivate();
    source.Deactivate();
    // No poll at all while away. The next poll succeeds in the foreground.
    Check(source.PendingLoss() && source.ObserveFocus(true) &&
            !source.PendingLoss() && !source.ObserveFocus(true),
          "deactivation survives return and cancels once");
    Check(source.Take(released, true) == firstRead &&
            !source.Changed(0, false) && source.Changed(0, true),
          "outside release cannot click, fresh down works");
  }

  StartMouse::Source early;
  early.Deactivate();
  Check(!early.ObserveFocus(true) && !early.Take(failed, true) &&
          early.Window(), "failed first read keeps resync pending");
  Check(early.Take(pressed, true) && !early.Changed(0, true) &&
          !early.Changed(0, false) && early.Changed(0, true),
        "a press from another app does not become the first click");

  StartMouse::Source window;
  window.Deactivate();
  Check(!window.ObserveFocus(true) && window.Changed(0, true) &&
          window.Take(pressed, true) && !window.Changed(0, true) &&
          window.Changed(0, false),
        "a fresh window click after returning survives handover");
}

void Timing()
{
  // No sleeps. Each call advances a simulated clock by a different amount.
  for (const bool trace : { false, true }) {
    for (const int status : { 0, -1, -2 }) {
      int reads = 0, acquires = 0, times = 0;
      long long us = 1000;
      auto sample = [&] {
        us += ++reads == 1 ? 31 : 17;
        return reads == 1 ? status : 0;
      };
      auto acquire = [&] {
        ++acquires;
        us += 2000000;
        return 1;
      };
      auto now = [&] {
        ++times;
        return us;
      };
      const auto poll = StartMouse::Poll(
        trace, sample, [](int result) { return result == -1; }, acquire, now);
      const bool retry = status == -1;
      Check(reads == (retry ? 2 : 1) && acquires == (retry ? 1 : 0),
            "retry only after a lost read");
      Check(poll.retried == retry && poll.first == status &&
              poll.result == (retry ? 0 : status),
            "keep initial failure and return the final status");
      Check(times == (trace ? (retry ? 4 : 2) : 0),
            "no clock reads outside the startup trace");
      Check(poll.readUs == (trace ? 31 : 0) &&
              poll.acquireUs == (trace && retry ? 2000000 : 0) &&
              poll.retryUs == (trace && retry ? 17 : 0),
            "time the acquire separately from the reads");
    }
  }
  int attempts = 0;
  const auto failed = StartMouse::Poll(
    false, [&] { return --attempts; }, [](int) { return true; },
    [] { return -3; }, [] { return 0; });
  Check(attempts == -2 && failed.acquired == -3 && failed.result == -2,
        "a failing retry is final");
}
}

int main()
{
  Layouts();
  Packets(16);
  Packets(20);
  Handover();
  AltTab();
  Timing();
  return failures ? 1 : 0;
}
