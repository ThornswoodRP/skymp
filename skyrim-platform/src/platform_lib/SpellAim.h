#pragma once
#include <cmath>

/*
  THORNSWOOD (Thornswood #10536). WHERE A SERVER NPC'S SPELL FLIES.

  A person's cast comes with the way they looked. A server NPC looks nowhere:
  its copy in each game thinks nothing for itself. The server says whom the
  spell is for, and each game aims it from its own copy of the NPC's hand at
  its own copy of the target, as it does with an arrow (ShotAim.h), because
  the two copies stand a little apart from where the server has them.

  The angles are the ones a projectile is launched with, in radians: x turns
  it up below zero, z is the heading from north to east.
*/
namespace SpellAim {
struct Angles
{
  float x = 0.f;
  float z = 0.f;
};

// The way is from the hand to what is aimed at.
inline Angles Towards(float x, float y, float z)
{
  return { -std::atan2(z, std::hypot(x, y)), std::atan2(x, y) };
}
}
