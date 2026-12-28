#pragma once
#include <cmath>
#include <optional>

// Where something carried in the hands would stand: on the ground the middle
// of the screen points at (Thornswood #10727). The person walks about with
// their own camera while they carry it, in first or third person, in a room or
// out of doors.
// No game types here, so misc/tests/placement_aim_test.cpp runs it. The rays
// themselves are the caller's.
namespace PlacementAim {

struct Point
{
  float x = 0.f, y = 0.f, z = 0.f;
};

struct Hit
{
  Point at;
  Point normal; // of length 1, out of what was hit
};

inline constexpr float kFloor =
  .65f; // a normal at least this upright is ground
inline constexpr float kOffWall = 32.f; // how far before a wall it is let down
inline constexpr float kDrop = 1024.f; // how far down the ground is looked for

inline Point Along(const Point& from, const Point& direction, float length)
{
  return { from.x + direction.x * length, from.y + direction.y * length,
           from.z + direction.z * length };
}

// direction is of length 1. carrier is the head of who carries it: the ray
// begins level with it, so nothing between a third person camera and its
// character is aimed at. cast(from, to) answers the nearest Hit, if any.
template <class Cast>
std::optional<Point> Find(const Point& camera, const Point& direction,
                          const Point& carrier, float reach, Cast&& cast)
{
  const float ahead = (carrier.x - camera.x) * direction.x +
    (carrier.y - camera.y) * direction.y +
    (carrier.z - camera.z) * direction.z;
  const Point from = Along(camera, direction, ahead > 0.f ? ahead : 0.f);
  Point over = Along(from, direction, reach);
  if (const std::optional<Hit> hit = cast(from, over)) {
    if (hit->normal.z >= kFloor)
      return hit->at;
    // A wall, or a ceiling: it stands on the ground before it.
    const float into = hit->normal.x * direction.x +
      hit->normal.y * direction.y + hit->normal.z * direction.z;
    over = Along(hit->at, hit->normal, into > 0.f ? -kOffWall : kOffWall);
  }
  const std::optional<Hit> ground =
    cast(over, Point{ over.x, over.y, over.z - kDrop });
  if (!ground)
    return std::nullopt;
  return ground->at;
}
}
