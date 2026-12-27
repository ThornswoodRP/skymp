#pragma once
#include <cmath>
#include <cstdint>

// Where the camera of the Character page and of the character choice stands
// (Thornswood #9329, #9833). It is the preview camera of the bought
// character package (SelectionCameraApi): the game's free camera, in front of
// the character's own body, with the whole of them in the picture. The
// package fills the screen with them from a fixed distance; here the page
// says where on the screen they belong, and the lens the game draws with says
// how far away that is. It is worked out once from the two, and no frame is
// measured against the last, so nothing zooms, hunts or swings.
// No game types here, so misc/tests/portrait_frame_test.cpp runs it.
namespace PortraitFrame {

inline constexpr float kHalfTurn = 3.14159265358979323846f;

// A place on the screen, in shares of it, y from the top.
struct Hole
{
  float x = 0.f, y = 0.f; // its middle
  float width = 0.f, height = 0.f;
};

// Where the character's feet and head were drawn.
struct Seen
{
  float x = 0.f, head = 0.f, feet = 0.f;
};

// The tangents of half the angle of view, across and up.
struct Lens
{
  float across = 0.f, up = 0.f;
};

// The camera, from the middle of the character's body. It looks level.
struct Pose
{
  float x = 0.f, y = 0.f, z = 0.f;
  float yaw = 0.f;
};

inline constexpr float kFill = 0.88f;      // the share of the hole's height the character takes
inline constexpr float kClose = 0.01f;     // of the screen: near enough to take the picture
inline constexpr float kDistance = 235.f;  // the package's own, until the lens is known

// The left half of the screen: the character choice has its list on the right.
inline constexpr Hole kLeftHalf{ 0.25f, 0.52f, 0.45f, 0.9f };

inline bool IsValid(const Hole& hole)
{
  return std::isfinite(hole.x) && std::isfinite(hole.y) &&
    std::isfinite(hole.width) && std::isfinite(hole.height) &&
    hole.width > 0.f && hole.height > 0.f && hole.x - hole.width / 2 >= 0.f &&
    hole.x + hole.width / 2 <= 1.f && hole.y - hole.height / 2 >= 0.f &&
    hole.y + hole.height / 2 <= 1.f;
}

inline bool IsValid(const Lens& lens)
{
  return std::isfinite(lens.across) && std::isfinite(lens.up) &&
    lens.across > 0.05f && lens.across < 20.f && lens.up > 0.05f && lens.up < 20.f;
}

// How much larger than whole the character may be drawn: at the most the hole
// holds their head and shoulders.
inline constexpr float kMostZoom = 4.f;

inline bool IsZoom(float zoom)
{
  return std::isfinite(zoom) && zoom >= 1.f && zoom <= kMostZoom;
}

// The head stays where it is drawn when they are whole, so the feet leave the
// hole first and closer always ends at the face.
inline bool Settled(const Hole& hole, const Seen& seen, float zoom = 1.f)
{
  return std::isfinite(seen.x) && std::isfinite(seen.head) && std::isfinite(seen.feet) &&
    std::abs(seen.x - hole.x) < kClose &&
    std::abs(seen.head - (hole.y - hole.height * kFill / 2)) < kClose &&
    std::abs((seen.feet - seen.head) - hole.height * kFill * zoom) < kClose * zoom;
}

// Straight before the character, or as far around them as the page has turned
// them. facing: the way the character looks, clockwise from north, as the
// game counts it. turned: how far around them the camera stands.
inline Pose Before(float facing, float turned)
{
  const float side = facing + turned;
  return { std::sin(side) * kDistance, std::cos(side) * kDistance, 0.f, side + kHalfTurn };
}

// The lens, from where a point 2 ahead, 1 to the right and 1 up was drawn,
// y from the top.
inline Lens LensFrom(float drawnX, float drawnY)
{
  return { 0.25f / (drawnX - 0.5f), 0.25f / (0.5f - drawnY) };
}

// The camera stands on the line the character looks along, so the page shows
// their face and not their cheek however far to the side the hole is, and
// looks past them by as much as the hole is from the middle of the screen.
// height: the character's, in game units. zoom: 1 is the whole of them.
inline Pose Place(const Hole& hole, const Lens& lens, float height, float facing, float turned,
                  float zoom = 1.f)
{
  const float depth = height / (hole.height * kFill * 2 * lens.up * zoom);
  const float aside = std::atan((2 * hole.x - 1) * lens.across);
  const float away = depth / std::cos(aside);
  const float side = facing + turned;
  return { std::sin(side) * away, std::cos(side) * away,
           (2 * hole.y - 1) * lens.up * depth + height / 2 * (1 - 1 / zoom), side + kHalfTurn - aside };
}
}
