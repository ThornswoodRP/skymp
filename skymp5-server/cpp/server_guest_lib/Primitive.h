#pragma once
#include "NiPoint3.h"
#include "libespm/espm.h"
#include <array>
#include <cstdint>
#include <vector>

// THORNSWOOD (Thornswood #9070, #9076). A placed reference's primitive (its
// XPRM): a box or a sphere the size the record says, at the reference's
// position, turned the way the game turns the reference's 3D.
class Primitive
{
public:
  // XPRM's type, as the game's BGSPrimitiveBox, BGSPrimitiveSphere,
  // BGSPrimitivePlane and BGSPrimitiveLine read it.
  enum class Shape : uint32_t
  {
    Box = 1,
    Sphere = 2,
    Plane = 3,
    Line = 4
  };

  struct Volume
  {
    NiPoint3 center;
    // Rows of the game's rotation: world = center + rotation * local.
    std::array<std::array<float, 3>, 3> rotation{};
    // XPRM's bounds: half sizes along the reference's own axes, or the
    // radius three times for a sphere.
    NiPoint3 halfSizes;
    Shape shape = Shape::Box;
  };

  // rotRad is in radians, as a record holds it. A reference's GetAngle() is
  // in degrees.
  static Volume CreateVolume(const NiPoint3& pos, const NiPoint3& rotRad,
                             const NiPoint3& boundsDiv2, Shape shape);
  static Volume CreateVolume(const espm::REFR* refr);

  // The game's rotation matrix for a reference's angles, from
  // TESObjectREFR::Update3DPosition (Address Library id 19517), which
  // builds it in id 70221 as X * Y * Z.
  static std::array<std::array<float, 3>, 3> RotationOf(
    const NiPoint3& rotRad);

  // The eight corners of a box volume (of the box around a sphere).
  static std::vector<NiPoint3> GetVertices(const Volume& volume);

  static bool IsInside(const NiPoint3& point, const Volume& volume);
};
