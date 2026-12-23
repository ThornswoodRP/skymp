#pragma once
#include <algorithm>
#include <cmath>

// Where the third person camera stands so the character fills the hole the
// Esc menu's You page has for them (Thornswood #9329). The game keeps its own
// zoom range and orbit point, so nothing here assumes either: each frame says
// where the character was drawn, and the next pose moves half of what is left.
// Half, because the pose set in one frame is first drawn in the next; the
// whole of it would answer a picture that is one frame old and swing for ever.
// No game types here, so misc/tests/portrait_frame_test.cpp runs it.
namespace PortraitFrame {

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

// The camera's offset to its right and up, in game units, and its zoom, 0 to 1.
struct Pose
{
  float across = 0.f, up = 0.f, zoom = 0.5f;
};

inline constexpr float kFill = 0.88f;  // the share of the hole's height the character takes
inline constexpr float kStep = 0.5f;   // how much of what is left one frame moves
inline constexpr float kClose = 0.01f; // of the screen: near enough to take the picture

inline bool IsValid(const Hole& hole)
{
  return std::isfinite(hole.x) && std::isfinite(hole.y) &&
    std::isfinite(hole.width) && std::isfinite(hole.height) &&
    hole.width > 0.f && hole.height > 0.f && hole.x - hole.width / 2 >= 0.f &&
    hole.x + hole.width / 2 <= 1.f && hole.y - hole.height / 2 >= 0.f &&
    hole.y + hole.height / 2 <= 1.f;
}

inline bool IsValid(const Seen& seen)
{
  return std::isfinite(seen.x) && std::isfinite(seen.head) &&
    std::isfinite(seen.feet) && seen.feet - seen.head > 0.001f;
}

inline bool Settled(const Hole& hole, const Seen& seen)
{
  return IsValid(seen) && std::abs(seen.x - hole.x) < kClose &&
    std::abs((seen.head + seen.feet) / 2 - hole.y) < kClose &&
    std::abs((seen.feet - seen.head) - hole.height * kFill) < kClose;
}

// height: the character's, in game units. distance: the camera's from them.
// range: how much further the camera stands at zoom 1 than at zoom 0.
// aspect: the screen's width over its height.
inline Pose Next(Pose now, const Hole& hole, const Seen& seen, float height,
                 float distance, float range, float aspect)
{
  if (!IsValid(seen) || !(height > 0.f) || !(distance > 0.f) ||
      !(range > 0.f) || !(aspect > 0.f))
    return now;
  const float drawn = seen.feet - seen.head;
  const float units = height / drawn; // game units in one screen's height
  now.across += kStep * (seen.x - hole.x) * aspect * units;
  now.up += kStep * (hole.y - (seen.head + seen.feet) / 2) * units;
  const float wanted = distance * drawn / (hole.height * kFill);
  now.zoom = std::clamp(now.zoom + kStep * (wanted - distance) / range, 0.f, 1.f);
  return now;
}
}
