// The Esc menu's portrait camera (Thornswood #9329): PortraitFrame.h moves the
// third person camera until the character fills the hole the page has for them.
// A pinhole camera stands in for the game's, drawing each pose one frame late
// as the game does, over the holes and bodies the page really has.
#include "PortraitFrame.h"
#include <cstdio>
#include <limits>

int failed = 0;
#define CHECK(x)                                                              \
  do {                                                                        \
    if (!(x)) {                                                               \
      ++failed;                                                               \
      std::printf("FAIL line %d: %s\n", __LINE__, #x);                        \
    }                                                                         \
  } while (0)

using namespace PortraitFrame;

struct Scene
{
  float height, aspect, tangent; // of half the upright angle of view
  float nearest, range, orbit;   // the orbit point's height over the feet

  float Distance(const Pose& pose) const { return nearest + pose.zoom * range; }
  Seen Draw(const Pose& pose) const
  {
    const float screen = 2 * tangent * Distance(pose); // units in its height
    const float eye = orbit + pose.up;
    return { 0.5f - pose.across / (screen * aspect), 0.5f + (eye - height) / screen,
             0.5f + eye / screen };
  }
};

int FramesToSettle(const Scene& scene, const Hole& hole, Pose& last)
{
  Pose pose, drawn = pose;
  int settledAt = -1;
  for (int frame = 0; frame < 240; ++frame) {
    const Seen seen = scene.Draw(drawn);
    if (!Settled(hole, seen))
      settledAt = -1;
    else if (settledAt < 0)
      settledAt = frame;
    const Pose next =
      Next(pose, hole, seen, scene.height, scene.Distance(drawn), scene.range, scene.aspect);
    drawn = pose;
    pose = next;
  }
  last = pose;
  return settledAt;
}

int main()
{
  const Hole page{ 0.16f, 0.52f, 0.203f, 0.453f };  // 260 by 390 on 1280 by 860
  const Hole wide{ 0.236f, 0.45f, 0.1f, 0.27f };    // the same on 2560 by 1440
  CHECK(IsValid(page) && IsValid(wide));

  for (const float height : { 90.f, 128.f, 140.f })       // small and tall races
    for (const float tangent : { 0.37f, 0.47f, 0.6f })    // 65 to 100 degrees across
      for (const float aspect : { 1.6f, 1.778f, 2.389f }) // 16:10, 16:9, 21:9
        for (const Hole& hole : { page, wide }) {
          Pose last;
          const int frames =
            FramesToSettle({ height, aspect, tangent, 40.f, 900.f, height * 0.8f }, hole, last);
          CHECK(frames >= 0 && frames < 60);
        }

  // Against a wall the game holds the camera nearer than it was asked: the
  // zoom stops at its end and the character still stands in the middle.
  Pose last;
  const Scene tight{ 128.f, 1.778f, 0.47f, 40.f, 60.f, 100.f };
  FramesToSettle(tight, page, last);
  CHECK(last.zoom == 1.f);
  const Seen near = tight.Draw(last);
  CHECK(std::abs(near.x - page.x) < kClose);
  CHECK(std::abs((near.head + near.feet) / 2 - page.y) < kClose);
  CHECK(!Settled(page, near));

  // A frame the character is not drawn in moves nothing.
  const Pose kept{ 3.f, 4.f, 0.25f };
  const float nan = std::numeric_limits<float>::quiet_NaN();
  for (const Seen& seen : { Seen{ nan, 0.2f, 0.8f }, Seen{ 0.5f, 0.8f, 0.2f }, Seen{} }) {
    const Pose same = Next(kept, page, seen, 128.f, 300.f, 900.f, 1.778f);
    CHECK(same.across == kept.across && same.up == kept.up && same.zoom == kept.zoom);
    CHECK(!Settled(page, seen));
  }

  // No hole at these.
  CHECK(!IsValid(Hole{}));
  CHECK(!IsValid(Hole{ 0.05f, 0.5f, 0.2f, 0.4f }));
  CHECK(!IsValid(Hole{ 0.5f, 0.9f, 0.2f, 0.4f }));
  CHECK(!IsValid(Hole{ nan, 0.5f, 0.2f, 0.4f }));

  if (failed == 0)
    std::printf("portrait camera: all passed\n");
  return failed ? 1 : 0;
}
