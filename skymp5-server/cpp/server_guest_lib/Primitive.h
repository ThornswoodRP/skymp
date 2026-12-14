#pragma once
#include "NiPoint3.h"
#include "libespm/CombineBrowser.h"
#include "libespm/espm.h"
#include <array>
#include <cstdint>
#include <optional>
#include <set>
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

  // THORNSWOOD (Thornswood #9077). The layer TESObjectREFR::InitHavok
  // (Address Library id 19718, through id 19737) gives an activator's
  // primitive that has no XTRI: L_ACTORZONE.
  static constexpr uint32_t kDefaultLayer = 22;
  // L_CHARCONTROLLER, the layer a person's body is on.
  static constexpr uint32_t kCharControllerLayer = 30;

  // The collision layers (COLL BNAM) whose volumes fire OnTriggerEnter and
  // OnTriggerLeave when a person walks in and out: the COLL is a trigger
  // volume (GNAM 0x1) and collides with L_CHARCONTROLLER, by either layer's
  // CNAM, as the game's collision filter takes them.
  static std::set<uint32_t> PersonTriggerLayers(
    const espm::CombineBrowser& browser);

  // Whether a placed reference's XPRM is a trigger volume people fire. The
  // game sets one up only for an activator (form type 0x18, id 19718), on
  // its XTRI layer or kDefaultLayer; a volume on any other layer only takes
  // clicks (L_NONCOLLIDABLE) or never meets a person at all.
  static bool FiresForPeople(const espm::Type& baseType,
                             const std::optional<uint32_t>& xtriLayer,
                             const std::set<uint32_t>& personTriggerLayers);
};
