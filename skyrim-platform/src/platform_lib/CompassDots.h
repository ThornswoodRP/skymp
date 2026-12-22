#pragma once
#include <cmath>
#include <cstdint>
#include <mutex>
#include <optional>
#include <utility>
#include <vector>

/*
  THORNSWOOD PATCH (Thornswood #9816). Dots on the game's own compass, one for
  each place a plugin names with setCompassDots: the members of your party.

  Nothing here knows the game. CompassDotsHook.cpp asks it where on the strip
  each dot goes and draws it there, which is what lets
  misc/tests/node/test_compass_dots_native.cpp test it.
*/
namespace CompassDots {

struct Dot
{
  double x = 0;
  double y = 0;
  uint32_t color = 0; // 0xRRGGBB
};

class List
{
public:
  static List& GetSingleton()
  {
    static List list;
    return list;
  }

  void Set(std::vector<Dot> next)
  {
    std::lock_guard lock(m);
    dots = std::move(next);
  }

  std::vector<Dot> Get() const
  {
    std::lock_guard lock(m);
    return dots;
  }

private:
  mutable std::mutex m;
  std::vector<Dot> dots;
};

constexpr double kDegrees = 180.0 / 3.14159265358979323846;

// Degrees clockwise from north, which is +Y, of something dx, dy away.
inline double Heading(double dx, double dy)
{
  return std::atan2(dx, dy) * kDegrees;
}

// The way a view looks, from the way its right hand points in the world. The
// right hand stays level however far up or down the view looks, so this
// holds where the forward direction has no length left on the ground.
inline double ViewHeading(double rightX, double rightY)
{
  return std::atan2(-rightY, rightX) * kDegrees;
}

// An angle brought to -180 up to 180.
inline double Turn(double degrees)
{
  return std::remainder(degrees, 360.0);
}

/*
  Where something `turn` degrees to the right of the view goes on the strip,
  in the coordinates of the movie's CompassRect.MarkerHolder, or nothing when
  it is past either end. The same sum as UpdateCompassMarkers in the game's
  HUDMenu.as, which places its own markers: the strip slides from zeroX to
  threeSixtyX over a full turn, and a mask maskWidth wide shows the part
  around the middle.
*/
inline std::optional<double> OnStrip(double turn, double maskWidth,
                                     double zeroX, double threeSixtyX,
                                     double rectX)
{
  const double full = std::abs(threeSixtyX - zeroX);
  if (!(full > 0) || !(maskWidth > 0) || !std::isfinite(rectX)) {
    return std::nullopt;
  }
  const double reach = maskWidth * 180.0 / full;
  if (!(std::abs(turn) < reach)) {
    return std::nullopt;
  }
  return -rectX + turn / reach * (maskWidth / 2.0);
}
}
