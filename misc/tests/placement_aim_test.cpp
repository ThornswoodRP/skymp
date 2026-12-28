// Where something carried in the hands would stand (Thornswood #10727):
// PlacementAim.h, over a room of planes: a floor, a wall, a table, a cliff.
#include "PlacementAim.h"
#include <cstdio>
#include <vector>

int failed = 0;
#define CHECK(x)                                                              \
  do {                                                                        \
    if (!(x)) {                                                               \
      ++failed;                                                               \
      std::printf("FAIL line %d: %s\n", __LINE__, #x);                        \
    }                                                                         \
  } while (0)

using namespace PlacementAim;

// A box the ray may hit from outside. A ray that starts inside one passes.
struct Box
{
  Point low, high;
};

struct Room
{
  std::vector<Box> boxes;
  int casts = 0;

  std::optional<Hit> operator()(const Point& from, const Point& to)
  {
    ++casts;
    std::optional<Hit> best;
    float least = 1.f;
    const float a[3] = { from.x, from.y, from.z }, b[3] = { to.x, to.y, to.z };
    for (const Box& box : boxes) {
      const float low[3] = { box.low.x, box.low.y, box.low.z };
      const float high[3] = { box.high.x, box.high.y, box.high.z };
      float in = -1.f, out = 1.f;
      int axis = -1;
      bool missed = false;
      for (int i = 0; i < 3; ++i) {
        const float d = b[i] - a[i];
        if (d == 0.f) {
          missed = missed || a[i] < low[i] || a[i] > high[i];
          continue;
        }
        const float one = (low[i] - a[i]) / d, two = (high[i] - a[i]) / d;
        const float enter = one < two ? one : two,
                    leave = one < two ? two : one;
        if (enter > in) {
          in = enter;
          axis = i;
        }
        if (leave < out)
          out = leave;
      }
      if (missed || axis < 0 || in < 0.f || in > out || in > least)
        continue;
      least = in;
      float n[3] = { 0, 0, 0 };
      n[axis] = b[axis] > a[axis] ? -1.f : 1.f;
      best = Hit{ { a[0] + (b[0] - a[0]) * in, a[1] + (b[1] - a[1]) * in,
                    a[2] + (b[2] - a[2]) * in },
                  { n[0], n[1], n[2] } };
    }
    return best;
  }
};

bool Near(const std::optional<Point>& p, float x, float y, float z)
{
  return p && std::abs(p->x - x) < .1f && std::abs(p->y - y) < .1f &&
    std::abs(p->z - z) < .1f;
}

Point Toward(float x, float y, float z)
{
  const float length = std::sqrt(x * x + y * y + z * z);
  return { x / length, y / length, z / length };
}

int main()
{
  const Box floor{ { -5000, -5000, -100 }, { 5000, 5000, 0 } };
  const Point head{ 0, 0, 110 };

  { // Looking down at the floor, first person: exactly where it is aimed.
    Room room{ { floor } };
    CHECK(Near(Find(head, Toward(0, 200, -110), head, 512, room), 0, 200, 0));
    CHECK(room.casts == 1);
  }
  { // Looking level, or up: at arm's reach, on the ground.
    Room room{ { floor } };
    CHECK(Near(Find(head, { 0, 1, 0 }, head, 512, room), 0, 512, 0));
    CHECK(Near(Find(head, Toward(0, 1, 1), head, 512, room), 0, 362.04f, 0));
  }
  { // Aimed at a wall: on the ground before it, not on the wall.
    Room room{ { floor, { { -500, 300, 0 }, { 500, 340, 400 } } } };
    CHECK(
      Near(Find(head, { 0, 1, 0 }, head, 512, room), 0, 300 - kOffWall, 0));
  }
  { // On a table when the table's top is aimed at.
    Room room{ { floor, { { -50, 150, 0 }, { 50, 250, 60 } } } };
    CHECK(Near(Find(head, Toward(0, 200, -50), head, 512, room), 0, 200, 60));
  }
  { // Third person: a post between the camera and its character is not aimed
    // at.
    Room room{ { floor, { { -20, -120, 0 }, { 20, -80, 300 } } } };
    const Point camera{ 0, -250, 140 };
    const auto at = Find(camera, Toward(0, 450, -140), head, 512, room);
    CHECK(Near(at, 0, 200, 0));
    // The reach is counted from the character, not from the camera.
    CHECK(
      Near(Find({ 0, -250, 110 }, { 0, 1, 0 }, head, 512, room), 0, 512, 0));
  }
  { // A normal that points along the ray is still a wall seen from this side.
    int cast = 0;
    const auto at =
      Find(head, { 0, 1, 0 }, head, 512,
           [&](const Point& from, const Point&) -> std::optional<Hit> {
             if (!cast++)
               return Hit{ { 0, 300, 110 }, { 0, 1, 0 } };
             return Hit{ { from.x, from.y, 0 }, { 0, 0, 1 } };
           });
    CHECK(Near(at, 0, 300 - kOffWall, 0));
  }
  { // Over a cliff with nothing below: nowhere to stand.
    Room room{ { { { -5000, -5000, -100 }, { 5000, 100, 0 } } } };
    CHECK(!Find(head, { 0, 1, 0 }, head, 512, room));
  }

  if (!failed)
    std::printf("placement aim: all passed\n");
  return failed ? 1 : 0;
}
