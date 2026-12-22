// Thornswood #9816. CompassDots.h, which says where on the strip of the
// game's own compass a dot goes. The numbers are the ones of the HUD movie the
// game runs with (hudmenu.swf): the strip stands at -200.75 facing north and
// slides to -1295.9 over a full turn, under a mask 296 wide. Every place is
// checked against the movie's own code, UpdateCompassMarkers, written out
// below as it stands in HUDMenu.as.
#undef NDEBUG
#include "CompassDots.h"
#include <cassert>
#include <cmath>
#include <iostream>

namespace {
constexpr double kZeroX = -200.75, kThreeSixtyX = -1295.9, kMask = 296.0;
constexpr double kPi = 3.14159265358979323846;

double Lerp(double from, double to, double min, double max, double at)
{
  return from + (at - min) / (max - min) * (to - from);
}

double RectX(double compassAngle)
{
  return Lerp(kZeroX, kThreeSixtyX, 0, 360, compassAngle);
}

// The movie's own sum. Nothing when the marker is off the bar.
std::optional<double> Movie(double center, double heading, double rectX)
{
  const double reach = kMask * 180 / std::abs(kThreeSixtyX - kZeroX);
  const double low = center - reach, high = center + reach;
  if (low < 0 && heading > 360 - center - reach) {
    heading -= 360;
  }
  if (high > 360 && heading < reach - (360 - center)) {
    heading += 360;
  }
  if (heading > low && heading < high) {
    return Lerp(-rectX - kMask / 2, -rectX + kMask / 2, low, high, heading);
  }
  return std::nullopt;
}

bool Near(double a, double b, double by = 1e-6)
{
  return std::abs(a - b) < by;
}
}

int main()
{
  using namespace CompassDots;

  // North is +Y and east is +X, clockwise.
  assert(Near(Heading(0, 100), 0));
  assert(Near(Heading(100, 0), 90));
  assert(Near(std::abs(Heading(0, -100)), 180));
  assert(Near(Heading(-100, 0), -90));

  // A view that looks east has its right hand to the south.
  assert(Near(ViewHeading(1, 0), 0));
  assert(Near(ViewHeading(0, -1), 90));
  assert(Near(ViewHeading(0, 1), -90));
  for (int d = -179; d < 180; ++d) {
    const double r = d * kPi / 180;
    // The row of the matrix also carries the scale of the field of view.
    assert(Near(ViewHeading(1.37 * std::cos(r), -1.37 * std::sin(r)), d));
  }

  assert(Near(Turn(350), -10));
  assert(Near(Turn(-350), 10));
  assert(Near(Turn(725), 5));

  // Straight ahead is the middle of the bar whichever way you look.
  assert(Near(*OnStrip(0, kMask, kZeroX, kThreeSixtyX, RectX(0)), 200.75));
  // Somebody to the right is right of the middle.
  assert(*OnStrip(20, kMask, kZeroX, kThreeSixtyX, RectX(0)) > 200.75);
  // Somebody behind you is not on it.
  assert(!OnStrip(180, kMask, kZeroX, kThreeSixtyX, RectX(0)));

  // Every way you look, every way they are: the same place as the movie
  // gives its own markers, on the bar and off it.
  int on = 0, off = 0;
  for (double view = 0.25; view < 360; view += 3) {
    for (double to = 0.1; to < 360; to += 3) {
      const double rectX = RectX(view);
      const auto movie = Movie(view, to, rectX);
      const auto ours =
        OnStrip(Turn(to - view), kMask, kZeroX, kThreeSixtyX, rectX);
      assert(movie.has_value() == ours.has_value());
      if (movie) {
        assert(Near(*movie, *ours));
        ++on;
      } else {
        ++off;
      }
    }
  }
  assert(on > 1000 && off > 1000);

  // A movie with no strip, or one not laid out yet, gets no dot.
  assert(!OnStrip(0, kMask, 0, 0, 0));
  assert(!OnStrip(0, 0, kZeroX, kThreeSixtyX, 0));
  assert(!OnStrip(0, kMask, kZeroX, kThreeSixtyX, std::nan("")));
  assert(!OnStrip(std::nan(""), kMask, kZeroX, kThreeSixtyX, 0));

  auto& list = List::GetSingleton();
  assert(list.Get().empty());
  list.Set({ { 1, 2, 0x9fcf92 }, { 3, 4, 0xe9d19b } });
  assert(list.Get().size() == 2 && list.Get()[1].color == 0xe9d19b);
  list.Set({});
  assert(list.Get().empty());

  std::cout << "CompassDots ok, " << on
            << " on the bar as the movie has them\n";
  return 0;
}
