#include <catch2/catch_all.hpp>

#include "MountStorm.h"
#include <limits>
#include <map>

namespace {
struct Ride
{
  MountStorm::Effect<int> effect;
  // The same numeric form ID can belong to a different horse after a load.
  std::map<int, float> speed{ { 1, 100.f }, { 2, 120.f } };
  int writes = 0;
  bool resolved = true;

  void Set(int handle, float rate, uint32_t id = 17, uint32_t expected = 17)
  {
    effect.Update(handle, id, expected, rate, speed[handle],
      [this](int target, float delta) {
        if (!resolved || !speed.count(target)) return false;
        speed[target] += delta;
        ++writes;
        return true;
      });
  }
};
}

TEST_CASE("Storm speed is taken once and restored independently", "[MountStorm]")
{
  Ride ride;
  ride.Set(1, 15);
  CHECK(ride.speed[1] == 85.f);
  ride.speed[1] += 5;
  for (int i = 0; i < 100; ++i) ride.Set(1, 15);
  CHECK(ride.writes == 1);
  CHECK(ride.speed[1] == 90.f);
  ride.Set(1, 0);
  CHECK(ride.speed[1] == 105.f);
  ride.Set(0, 0);
  CHECK(ride.writes == 2);
}

TEST_CASE("A storm follows the rider and respects the horse's speed", "[MountStorm]")
{
  Ride ride;
  ride.Set(1, 15);
  ride.Set(2, 15, 24, 24);
  CHECK(ride.speed[1] == 100.f);
  CHECK(ride.speed[2] == 102.f);
  ride.Set(2, 12, 24, 24);
  CHECK(ride.speed[2] == Catch::Approx(105.6f));
  ride.Set(2, 12, 24, 17);
  CHECK(ride.speed[2] == 120.f);
  ride.Set(2, 15);
  ride.Set(0, 0);
  CHECK(ride.speed[2] == 120.f);
}

TEST_CASE("Lost handles and reused form IDs cannot transfer a storm", "[MountStorm]")
{
  Ride ride;
  ride.resolved = false;
  ride.Set(1, 15);
  ride.resolved = true;
  ride.Set(1, 15);
  CHECK(ride.speed[1] == 85.f);
  ride.speed.erase(1);
  ride.Set(2, 15);
  CHECK(ride.speed.count(1) == 0);
  CHECK(ride.speed[2] == 102.f);
  ride.effect.Forget();
  ride.speed[2] = 100.f;
  ride.Set(0, 0);
  CHECK(ride.speed[2] == 100.f);
  ride.Set(2, 15);
  CHECK(ride.speed[2] == 85.f);
}

TEST_CASE("A missing rider or invalid rate cannot modify a horse", "[MountStorm]")
{
  Ride ride;
  ride.Set(0, 15);
  ride.Set(1, 15, 0, 0);
  ride.Set(1, 15, 17, 24);
  ride.Set(1, -1);
  ride.Set(1, 100);
  ride.Set(1, std::numeric_limits<float>::infinity());
  ride.Set(1, std::numeric_limits<float>::quiet_NaN());
  CHECK(ride.writes == 0);
  ride.Set(1, 15);
  ride.Set(1, std::numeric_limits<float>::quiet_NaN());
  CHECK(ride.speed[1] == 100.f);
}

TEST_CASE("A refused load leaves the old horse ready for the next ride", "[MountStorm]")
{
  Ride ride;
  ride.Set(1, 15);
  ride.effect.Clear([&](int h, float delta) { ride.speed.at(h) += delta; });
  CHECK(ride.speed[1] == 100.f);
  ride.Set(1, 15);
  CHECK(ride.speed[1] == 85.f);
  ride.Set(0, 0);
  CHECK(ride.speed[1] == 100.f);
}

TEST_CASE("A queued storm expires on clear, remount or load", "[MountStorm]")
{
  MountStorm::Requests queue;
  CHECK(queue.Submit(false) == 0);
  auto first = queue.Submit(true);
  CHECK(queue.Current(first));
  auto second = queue.Submit(true);
  CHECK_FALSE(queue.Current(first));
  CHECK(queue.Current(second));
  auto clear = queue.Submit(false);
  CHECK_FALSE(queue.Current(second));
  CHECK(queue.Current(clear));
  CHECK(queue.Submit(false) == 0);
  CHECK(queue.Current(clear));
  auto next = queue.Submit(true);
  CHECK_FALSE(queue.Current(clear));
  queue.Invalidate();
  CHECK_FALSE(queue.Current(next));
  CHECK(queue.Current(queue.Submit(true)));
}
