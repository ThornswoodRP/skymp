// The camera of the Character page and the character choice (Thornswood
// #9329, #9833): PortraitFrame.h puts the character in the hole the page has
// for them. A pinhole camera stands in for the game's, over the screens, the
// races, the angles of view and the holes the page really has.
#include "PortraitFrame.h"
#include <cstdio>
#include <initializer_list>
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

struct Point
{
  float x, y, depth;
};

// A point from the middle of the body, as the camera draws it.
Point Draw(const Pose& camera, const Lens& lens, float x, float y, float z)
{
  const float dx = x - camera.x, dy = y - camera.y, dz = z - camera.z;
  const float ahead = dx * std::sin(camera.yaw) + dy * std::cos(camera.yaw);
  const float right = dx * std::cos(camera.yaw) - dy * std::sin(camera.yaw);
  return { 0.5f + right / ahead / lens.across / 2, 0.5f - dz / ahead / lens.up / 2, ahead };
}

Seen Body(const Pose& camera, const Lens& lens, float height)
{
  const Point head = Draw(camera, lens, 0, 0, height / 2);
  const Point feet = Draw(camera, lens, 0, 0, -height / 2);
  return { (head.x + feet.x) / 2, head.y, feet.y };
}

int main()
{
  const Hole page{ 0.16f, 0.52f, 0.203f, 0.453f }; // 260 by 390 on 1280 by 860
  const Hole wide{ 0.24f, 0.41f, 0.1f, 0.36f };    // 344 by 516 on 3440 by 1440
  const Hole edge{ 0.06f, 0.5f, 0.1f, 0.5f };      // near the side of a 32:9 screen
  CHECK(IsValid(page) && IsValid(wide) && IsValid(edge) && IsValid(kLeftHalf));

  for (const float height : { 60.f, 90.f, 128.f, 140.f })       // a Riekling to a High Elf
    for (const float up : { 0.37f, 0.47f, 0.6f })               // 65 to 100 degrees across
      for (const float aspect : { 1.6f, 1.778f, 2.389f, 3.556f }) // 16:10, 16:9, 21:9, 32:9
        for (const float facing : { 0.f, 1.f, -2.5f })
          for (const float turned : { 0.f, 0.8f, -3.f })
            for (const Hole& hole : { page, wide, edge, kLeftHalf }) {
              const Lens lens{ up * aspect, up };
              const Pose camera = Place(hole, lens, height, facing, turned);
              CHECK(Settled(hole, Body(camera, lens, height)));
              CHECK(Draw(camera, lens, 0, 0, 0).depth > 0.f);
              // It stands where they look, whatever side the hole is on.
              const float side = std::atan2(camera.x, camera.y) - facing - turned;
              CHECK(std::abs(std::sin(side)) < 0.001f && std::cos(side) > 0.f);
              // Closer: the head stays where it was and the feet leave the hole.
              const float head = Body(camera, lens, height).head;
              for (const float zoom : { 1.5f, kMostZoom }) {
                const Pose closer = Place(hole, lens, height, facing, turned, zoom);
                const Seen seen = Body(closer, lens, height);
                CHECK(Settled(hole, seen, zoom) && !Settled(hole, seen));
                CHECK(std::abs(seen.head - head) < 0.001f && seen.feet > hole.y + hole.height / 2);
              }
            }

  // The first frame, before the lens is known, is the package's own: straight
  // before them, whole and in the middle. The lens is read off that frame.
  for (const float facing : { 0.f, 2.f }) {
    const Lens lens{ 1.12f, 0.47f };
    const Pose first = Before(facing, 0.f);
    const Seen seen = Body(first, lens, 128.f);
    CHECK(std::abs(seen.x - 0.5f) < 0.001f && seen.head > 0.f && seen.feet < 1.f);
    const float x = first.x + std::sin(first.yaw) * 2 + std::cos(first.yaw);
    const float y = first.y + std::cos(first.yaw) * 2 - std::sin(first.yaw);
    const Point corner = Draw(first, lens, x, y, first.z + 1);
    const Lens read = LensFrom(corner.x, corner.y);
    CHECK(IsValid(read));
    CHECK(std::abs(read.across - lens.across) < 0.001f && std::abs(read.up - lens.up) < 0.001f);
  }
  // A camera that isn't the one that was placed gives no lens.
  CHECK(!IsValid(LensFrom(0.5f, 0.5f)));
  CHECK(!IsValid(LensFrom(0.2f, 0.2f)));

  // Not in the hole: beside it, too big, not drawn.
  const float nan = std::numeric_limits<float>::quiet_NaN();
  const float half = page.height * kFill / 2;
  CHECK(Settled(page, { page.x, page.y - half, page.y + half }));
  CHECK(!Settled(page, { page.x + 0.05f, page.y - half, page.y + half }));
  CHECK(!Settled(page, { page.x, page.y - 2 * half, page.y + 2 * half }));
  CHECK(!Settled(page, { nan, page.y - half, page.y + half }));

  CHECK(IsZoom(1.f) && IsZoom(kMostZoom) && !IsZoom(0.9f) && !IsZoom(kMostZoom + 1) && !IsZoom(nan));

  // No hole at these.
  CHECK(!IsValid(Hole{}));
  CHECK(!IsValid(Hole{ 0.05f, 0.5f, 0.2f, 0.4f }));
  CHECK(!IsValid(Hole{ 0.5f, 0.9f, 0.2f, 0.4f }));
  CHECK(!IsValid(Hole{ nan, 0.5f, 0.2f, 0.4f }));

  if (failed == 0)
    std::printf("portrait camera: all passed\n");
  return failed ? 1 : 0;
}
