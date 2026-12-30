#pragma once
#include <cmath>

// The angle sp.setCameraFOV gives the player's camera, in degrees
// (Thornswood #7200). A perspective camera needs an angle above 0 and below
// 180: at 0 or 180 its frustum has no width or no depth, and NaN or infinity
// would go into the frustum the renderer draws with. No game types here, so
// misc/tests/camera_fov_test.cpp runs it without the game.
namespace CameraFov {
inline bool IsValid(double degrees)
{
  return std::isfinite(degrees) && degrees > 0.0 && degrees < 180.0;
}

// The display settings are the inputs used when Skyrim resets the lenses.
// A view or zoom can temporarily have different live angles. Only a change
// from Settings should set the live angles, never a periodic update (#4642).
struct Lenses
{
  float* world = nullptr;
  float* firstPerson = nullptr;
};

class Preference
{
public:
  bool Active() const { return applied != 0; }

  bool Set(float angle, Lenses defaults, Lenses camera)
  {
    if (!IsValid(angle) || !Usable(defaults))
      return false;
    if (applied == angle && *defaults.world == angle &&
        *defaults.firstPerson == angle)
      return true;

    // Keep each original separately, including a later choice by another
    // plugin. Hold no pointers to the player camera or to settings.
    if (!Active() || *defaults.world != applied)
      previousWorld = *defaults.world;
    if (!Active() || *defaults.firstPerson != applied)
      previousFirst = *defaults.firstPerson;
    *defaults.world = *defaults.firstPerson = applied = angle;
    if (camera.world && camera.firstPerson)
      *camera.world = *camera.firstPerson = angle;
    return true;
  }

  bool Clear(Lenses defaults, Lenses camera)
  {
    if (!Active())
      return true;
    // A settings reload may temporarily leave us with only one angle.
    // Keep both originals for the next attempt in that case.
    if (!Usable(defaults))
      return false;
    Restore(defaults.world, camera.world, previousWorld);
    Restore(defaults.firstPerson, camera.firstPerson, previousFirst);
    applied = 0;
    return true;
  }

private:
  static bool Usable(Lenses pair)
  {
    return pair.world && pair.firstPerson && pair.world != pair.firstPerson &&
      IsValid(*pair.world) && IsValid(*pair.firstPerson);
  }

  void Restore(float* setting, float* live, float previous) const
  {
    if (*setting == applied)
      *setting = previous;
    if (live && *live == applied)
      *live = *setting;
  }

  float applied = 0, previousWorld = 0, previousFirst = 0;
};
}
