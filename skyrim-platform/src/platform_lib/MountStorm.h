#pragma once
#include <atomic>
#include <cmath>
#include <cstdint>

// Thornswood #8843. The client reports a rider and the server's storm
// percentage. Only the game thread reads the actual mount or changes speed.
namespace MountStorm {
class Requests
{
public:
  // Called by the JS worker. Clear once after the last storm, including
  // when the rider disappears. A clear sky otherwise needs no game tasks.
  uint64_t Submit(bool storm)
  {
    if (!storm && !requested) return 0;
    requested = storm;
    return ++serial;
  }

  bool Current(uint64_t ticket) const { return ticket && ticket == serial; }
  void Invalidate() { ++serial; }

private:
  bool requested = false;
  std::atomic<uint64_t> serial{0};
};

template <class Handle> class Effect
{
public:
  // Handles distinguish a replacement horse even if its form ID is reused.
  // Leave every other modifier alone, including changes made during the ride.
  template <class Adjust>
  void Update(Handle actual, uint32_t actualId, uint32_t expectedId,
              float penalty, float speed, Adjust adjust)
  {
    if (!actual || !expectedId || actualId != expectedId ||
        !(penalty > 0.f && penalty < 100.f)) {
      actual = {};
    }
    if (target && target != actual) Clear(adjust);
    if (!actual || (target && rate == penalty)) return;

    const float next = (speed + amount) * (penalty / 100.f);
    if (next > 0.f && std::isfinite(next) && adjust(actual, amount - next)) {
      target = actual;
      rate = penalty;
      amount = next;
    }
  }

  // Restore the old actor before loading, while the handle still belongs
  // to this world. A refused load can leave the current horse in place.
  template <class Adjust> void Clear(Adjust adjust)
  {
    if (target) adjust(target, amount);
    Forget();
  }
  void Forget()
  {
    target = {};
    rate = amount = 0.f;
  }

private:
  Handle target{};
  float rate = 0.f;
  float amount = 0.f;
};
}
