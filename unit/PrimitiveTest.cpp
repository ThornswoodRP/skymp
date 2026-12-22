#include "TestUtils.hpp"
#include <catch2/catch_all.hpp>

#include "MpActor.h"
#include "MpObjectReference.h"
#include "Primitive.h"
#include "libespm/Loader.h"

#include <algorithm>
#include <cmath>

extern espm::Loader& GetEspmLoader();
PartOne& GetPartOne();

// THORNSWOOD (Thornswood #9070, #9076). A trigger box is its record's half
// sizes along the reference's own axes, turned the way the game turns the
// reference's 3D: TESObjectREFR::Update3DPosition builds X * Y * Z from the
// three angles (Primitive::RotationOf says where in SkyrimSE.exe). Turned
// around Z alone, ahead is where a person facing the same angle looks
// (MpActor::GetViewDirection) and right is ahead turned a quarter
// clockwise. Upstream SkyMP issue 1005 measured the server's boxes about 67
// degrees off: the server built them from degrees read as radians, with the
// two half sizes swapped and turned the other way, and it never tilted them.
// A sphere's record holds its radius. A named namespace: the unit sources
// build in batches (cmake/thornswood_unity_build.cmake), so the tests sit in
// it too and nothing of it reaches the next file.
namespace primitive_box_test {
constexpr float kBoxPi = 3.14159265358979f;

// The reference's own axes in the world: where its local +x, +y and +z go.
struct Axes
{
  NiPoint3 right;
  NiPoint3 ahead;
  NiPoint3 up;
};

Axes AxesAt(float angleZRadians)
{
  return { { std::cos(angleZRadians), -std::sin(angleZRadians), 0 },
           { std::sin(angleZRadians), std::cos(angleZRadians), 0 },
           { 0, 0, 1 } };
}

Axes AxesOf(const std::array<std::array<float, 3>, 3>& r)
{
  return { { r[0][0], r[1][0], r[2][0] },
           { r[0][1], r[1][1], r[2][1] },
           { r[0][2], r[1][2], r[2][2] } };
}

NiPoint3 At(const NiPoint3& pos, const Axes& axes, float right, float ahead,
            float up)
{
  return pos + axes.right * right + axes.ahead * ahead + axes.up * up;
}

bool SameCorners(std::vector<NiPoint3> a, std::vector<NiPoint3> b)
{
  if (a.size() != b.size()) {
    return false;
  }
  for (auto& corner : a) {
    auto found = std::find_if(b.begin(), b.end(), [&](const NiPoint3& c) {
      return (c - corner).Length() < 1.f;
    });
    if (found == b.end()) {
      return false;
    }
    b.erase(found);
  }
  return true;
}

std::vector<NiPoint3> CornersAlongAxes(const NiPoint3& pos, const Axes& axes,
                                       const NiPoint3& half)
{
  std::vector<NiPoint3> res;
  for (float x : { -1.f, 1.f })
    for (float y : { -1.f, 1.f })
      for (float z : { -1.f, 1.f })
        res.push_back(At(pos, axes, x * half.x, y * half.y, z * half.z));
  return res;
}

// Checks a box against its own axes: just inside each face is in, just
// outside it is out.
void CheckBox(const MpObjectReference& box, const Axes& axes,
              const NiPoint3& half)
{
  const auto& pos = box.GetPos();
  for (float sign : { -1.f, 1.f }) {
    CHECK(
      box.IsPointInsidePrimitive(At(pos, axes, sign * half.x * 0.9f, 0, 0)));
    CHECK(
      box.IsPointInsidePrimitive(At(pos, axes, 0, sign * half.y * 0.9f, 0)));
    CHECK(
      box.IsPointInsidePrimitive(At(pos, axes, 0, 0, sign * half.z * 0.9f)));
    CHECK_FALSE(box.IsPointInsidePrimitive(
      At(pos, axes, sign * (half.x * 1.1f + 1.f), 0, 0)));
    CHECK_FALSE(box.IsPointInsidePrimitive(
      At(pos, axes, 0, sign * (half.y * 1.1f + 1.f), 0)));
    CHECK_FALSE(box.IsPointInsidePrimitive(
      At(pos, axes, 0, 0, sign * (half.z * 1.1f + 1.f))));
  }
}

struct Record
{
  NiPoint3 pos;
  NiPoint3 rotRad;
  NiPoint3 half;
  uint32_t type = 0;
};

Record ReadRecord(uint32_t formId)
{
  auto& br = GetEspmLoader().GetBrowser();
  auto refr = espm::Convert<espm::REFR>(br.LookupById(formId).rec);
  REQUIRE(refr);
  espm::CompressedFieldsCache cache;
  auto data = refr->GetData(cache);
  REQUIRE(data.loc);
  REQUIRE(data.boundsDiv2);
  Record res{ { data.loc->pos[0], data.loc->pos[1], data.loc->pos[2] },
              { data.loc->rotRadians[0], data.loc->rotRadians[1],
                data.loc->rotRadians[2] },
              { data.boundsDiv2[0], data.boundsDiv2[1], data.boundsDiv2[2] },
              data.primitiveType };
  UNSCOPED_INFO(std::hex << formId << std::dec << " record pos " << res.pos.x
                         << ", " << res.pos.y << ", " << res.pos.z << " rot "
                         << res.rotRad.x << ", " << res.rotRad.y << ", "
                         << res.rotRad.z << " half " << res.half.x << ", "
                         << res.half.y << ", " << res.half.z << " type "
                         << res.type);
  return res;
}

TEST_CASE("A trigger box lies along its reference's own axes",
          "[primitive][9070]")
{
  auto& p = GetPartOne();
  const NiPoint3 pos(1000, 2000, 300);
  const NiPoint3 half(200, 20, 50);

  for (float degrees : { 0.f, 30.f, 90.f, 200.f, 293.f }) {
    INFO("angle " << degrees);
    const uint32_t boxId = 0xff00b070;
    const uint32_t personId = 0xff00b071;
    p.worldState.AddForm(
      std::make_unique<MpObjectReference>(
        LocationalData{ pos, { 0, 0, degrees }, FormDesc::Tamriel() },
        p.CreateFormCallbacks(), 0, "ACTI", half),
      boxId);
    auto& box = p.worldState.GetFormAt<MpObjectReference>(boxId);

    // Ahead is where a person turned to the same angle looks.
    p.CreateActor(personId, pos, degrees, 0x3c);
    const NiPoint3 looks =
      p.worldState.GetFormAt<MpActor>(personId).GetViewDirection();
    const Axes axes = AxesAt(degrees * kBoxPi / 180.f);
    CHECK((looks - axes.ahead).Length() < 0.001f);

    CheckBox(box, axes, half);

    // The long side runs right and left, never ahead.
    CHECK_FALSE(box.IsPointInsidePrimitive(pos + axes.ahead * 180.f));

    // Not the old box: half sizes swapped and turned the other way.
    const float r = degrees * kBoxPi / 180.f;
    const NiPoint3 oldLong(std::cos(r), std::sin(r), 0);
    if (std::abs(std::sin(2 * r)) > 0.2f) {
      CHECK_FALSE(box.IsPointInsidePrimitive(pos + oldLong * 180.f));
    }

    // Not degrees read as radians either.
    const Axes misread = AxesAt(degrees);
    if (std::abs(std::sin(degrees - r)) > 0.2f) {
      CHECK_FALSE(box.IsPointInsidePrimitive(pos + misread.right * 180.f));
    }

    p.worldState.DestroyForm(personId);
    p.worldState.DestroyForm(boxId);
  }
}

TEST_CASE("The game's rotation is X times Y times Z", "[primitive][9076]")
{
  const float x = 0.3f, y = -0.7f, z = 2.1f;
  auto single = [](int axis, float a) {
    NiPoint3 angles(0, 0, 0);
    angles[axis] = a;
    return Primitive::RotationOf(angles);
  };
  auto mul = [](const std::array<std::array<float, 3>, 3>& a,
                const std::array<std::array<float, 3>, 3>& b) {
    std::array<std::array<float, 3>, 3> res{};
    for (int i = 0; i < 3; ++i)
      for (int j = 0; j < 3; ++j)
        for (int k = 0; k < 3; ++k)
          res[i][j] += a[i][k] * b[k][j];
    return res;
  };

  // Each single turn, as id 70221 lays it out.
  const auto rx = single(0, x);
  CHECK(rx[1][1] == Catch::Approx(std::cos(x)));
  CHECK(rx[1][2] == Catch::Approx(std::sin(x)));
  CHECK(rx[2][1] == Catch::Approx(-std::sin(x)));
  const auto ry = single(1, y);
  CHECK(ry[0][2] == Catch::Approx(-std::sin(y)));
  CHECK(ry[2][0] == Catch::Approx(std::sin(y)));
  const auto rz = single(2, z);
  CHECK(rz[0][1] == Catch::Approx(std::sin(z)));
  CHECK(rz[1][0] == Catch::Approx(-std::sin(z)));

  const auto all = Primitive::RotationOf({ x, y, z });
  const auto expected = mul(rx, mul(ry, rz));
  for (int i = 0; i < 3; ++i)
    for (int j = 0; j < 3; ++j)
      CHECK(all[i][j] == Catch::Approx(expected[i][j]).margin(1e-6));
}

TEST_CASE("A sphere trigger is round", "[primitive][9076]")
{
  const auto sphere =
    Primitive::CreateVolume({ 100, 200, 300 }, { 0.4f, 0.2f, 1.1f },
                            { 256, 256, 256 }, Primitive::Shape::Sphere);
  CHECK(Primitive::IsInside({ 100 + 250, 200, 300 }, sphere));
  CHECK(Primitive::IsInside({ 100, 200, 300 - 250 }, sphere));
  // The corner of the cube around it is not in it.
  CHECK_FALSE(
    Primitive::IsInside({ 100 + 200, 200 + 200, 300 + 100 }, sphere));
  CHECK_FALSE(Primitive::IsInside({ 100 + 260, 200, 300 }, sphere));
}

TEST_CASE("GetPrimitiveVertices", "[primitive][espm]")
{
  auto& br = GetEspmLoader().GetBrowser();
  auto refr = espm::Convert<espm::REFR>(br.LookupById(0xeeb).rec);
  REQUIRE(refr);
  const auto record = ReadRecord(0xeeb);
  CHECK(record.type == 1);

  CHECK(SameCorners(
    Primitive::GetVertices(Primitive::CreateVolume(refr)),
    CornersAlongAxes(record.pos, AxesAt(record.rotRad.z), record.half)));
}

TEST_CASE("IsInsidePrimitive", "[primitive][espm]")
{
  auto& br = GetEspmLoader().GetBrowser();
  auto refr = espm::Convert<espm::REFR>(br.LookupById(0xeeb).rec);
  REQUIRE(refr);
  const auto record = ReadRecord(0xeeb);
  const Axes axes = AxesAt(record.rotRad.z);
  const auto& half = record.half;
  const auto volume = Primitive::CreateVolume(refr);

  CHECK(Primitive::IsInside(
    At(record.pos, axes, half.x * 0.9f, half.y * 0.9f, 0), volume));
  CHECK_FALSE(Primitive::IsInside(
    At(record.pos, axes, half.x * 1.1f + 1.f, half.y * 0.5f, 0), volume));
  CHECK_FALSE(Primitive::IsInside(
    At(record.pos, axes, half.x * 0.5f, half.y * 1.1f + 1.f, 0), volume));
}

// A measured cell: the trigger boxes of Shroud Hearth Barrow (the second
// trigger of #8792), read as the server places them, match their records.
TEST_CASE("Shroud Hearth's trigger box matches its record",
          "[primitive][espm][9070]")
{
  auto& p = GetPartOne();
  const uint32_t triggerId = 0x6f84f;
  const auto record = ReadRecord(triggerId);
  // The box turns around Z only; this one is not tilted.
  CHECK(std::abs(record.rotRad.x) < 0.001f);
  CHECK(std::abs(record.rotRad.y) < 0.001f);

  auto& trigger = p.worldState.GetFormAt<MpObjectReference>(triggerId);
  REQUIRE(trigger.HasPrimitive());
  CHECK((trigger.GetPos() - record.pos).Length() < 0.01f);

  CheckBox(trigger, AxesAt(record.rotRad.z), record.half);
}

// A measured cell with a tilted trigger: Ironbind Barrow's 0x43aea
// (defaultActivateSelfTRIG) is turned 90 degrees around X and 270 around Z,
// half sizes 194.4, 211.9 and 64. X * Z stands it up: 211.9 along world X,
// 64 along world Y and 194.4 along world Z. Turned around Z alone, as the
// server did before, it lay flat, 64 high.
TEST_CASE("Ironbind Barrow's tilted trigger stands up",
          "[primitive][espm][9076]")
{
  auto& p = GetPartOne();
  const uint32_t triggerId = 0x43aea;
  const auto record = ReadRecord(triggerId);
  REQUIRE(record.rotRad.x == Catch::Approx(kBoxPi / 2).margin(0.01));

  auto& trigger = p.worldState.GetFormAt<MpObjectReference>(triggerId);
  REQUIRE(trigger.HasPrimitive());
  const NiPoint3 c = trigger.GetPos();

  CHECK(trigger.IsPointInsidePrimitive(c + NiPoint3(200, 0, 0)));
  CHECK(trigger.IsPointInsidePrimitive(c + NiPoint3(0, 55, 0)));
  CHECK(trigger.IsPointInsidePrimitive(c + NiPoint3(0, 0, 180)));
  CHECK(trigger.IsPointInsidePrimitive(c + NiPoint3(0, 0, -180)));
  CHECK_FALSE(trigger.IsPointInsidePrimitive(c + NiPoint3(225, 0, 0)));
  CHECK_FALSE(trigger.IsPointInsidePrimitive(c + NiPoint3(0, 75, 0)));
  CHECK_FALSE(trigger.IsPointInsidePrimitive(c + NiPoint3(0, 0, 205)));

  CheckBox(trigger, AxesOf(Primitive::RotationOf(record.rotRad)), record.half);
}

// A measured cell with a sphere: Graywinter Watch's 0xe7eb4
// (dunHunterGuardianTrig), radius 256.
TEST_CASE("Graywinter Watch's sphere trigger is round",
          "[primitive][espm][9076]")
{
  auto& p = GetPartOne();
  const uint32_t triggerId = 0xe7eb4;
  const auto record = ReadRecord(triggerId);
  REQUIRE(record.type == 2);
  REQUIRE(record.half.x == Catch::Approx(256));

  auto& trigger = p.worldState.GetFormAt<MpObjectReference>(triggerId);
  REQUIRE(trigger.HasPrimitive());
  const NiPoint3 c = trigger.GetPos();
  CHECK(trigger.IsPointInsidePrimitive(c + NiPoint3(0, 0, 250)));
  CHECK(trigger.IsPointInsidePrimitive(c + NiPoint3(-250, 0, 0)));
  CHECK_FALSE(trigger.IsPointInsidePrimitive(c + NiPoint3(200, 200, 0)));
  CHECK_FALSE(trigger.IsPointInsidePrimitive(c + NiPoint3(0, 0, 262)));
}
// The collision layers whose volumes the game fires for a person, read from
// the COLL records: L_TRIGGER 12, L_ACTORZONE 22, L_GASTRAP 24,
// L_LIVING_AND_DEAD_ACTORS 52 and L_TRAP_TRIGGER 54. Not L_NONCOLLIDABLE 15
// (click volumes), L_PROJECTILEZONE 23, L_DEADACTORZONE 47,
// L_TRIGGER_FALLINGTRAP 48, L_SPELLTRIGGER 51, nor L_CHARCONTROLLER 30.
TEST_CASE("Only layers the game fires for people are trigger layers",
          "[primitive][espm][9077]")
{
  auto& p = GetPartOne();
  const auto layers =
    Primitive::PersonTriggerLayers(p.worldState.GetEspm().GetBrowser());
  for (uint32_t layer : { 12u, 22u, 24u, 52u, 54u }) {
    INFO("layer " << layer);
    CHECK(layers.count(layer) == 1);
  }
  for (uint32_t layer : { 15u, 23u, 30u, 47u, 48u, 51u }) {
    INFO("layer " << layer);
    CHECK(layers.count(layer) == 0);
  }

  const espm::Type acti("ACTI"), furn("FURN"), cont("CONT");
  CHECK(Primitive::FiresForPeople(acti, std::nullopt, layers));
  CHECK(Primitive::FiresForPeople(acti, 12u, layers));
  CHECK_FALSE(Primitive::FiresForPeople(acti, 15u, layers));
  CHECK_FALSE(Primitive::FiresForPeople(acti, 47u, layers));
  CHECK_FALSE(Primitive::FiresForPeople(furn, std::nullopt, layers));
  CHECK_FALSE(Primitive::FiresForPeople(cont, std::nullopt, layers));
}

// Volumes that were never triggers in the game are not triggers on the
// server: a click volume (Labyrinthian's bust trigger, L_NONCOLLIDABLE), a
// dead body zone (DB08HideBodyTrigger, L_DEADACTORZONE) and the primitives
// of a chopping block and a barrel. Shroud Hearth's, with no XTRI, is one.
TEST_CASE("Click volumes and furniture primitives are not triggers",
          "[primitive][espm][9077]")
{
  auto& p = GetPartOne();
  const std::pair<uint32_t, const char*> notTriggers[] = {
    { 0xf8497, "dunLabyrinthianBustTriggerMaster, layer 15" },
    { 0x5a9dd, "DB08HideBodyTrigger, layer 47" },
    { 0xfed09, "WoodChoppingBlock (FURN)" },
    { 0xc7f2a, "BarrelFood01 (CONT)" },
  };
  for (const auto& [id, name] : notTriggers) {
    INFO(name);
    auto& ref = p.worldState.GetFormAt<MpObjectReference>(id);
    CHECK_FALSE(ref.HasPrimitive());
    CHECK(ref.GetTriggerObjectCount() == 0);
  }
  CHECK(p.worldState.GetFormAt<MpObjectReference>(0x6f84f).HasPrimitive());
  CHECK(p.worldState.GetFormAt<MpObjectReference>(0x71658).HasPrimitive());
}

// THORNSWOOD (Thornswood #8991). A pressure plate's trigger is a phantom in
// its model, not an XPRM: Bleak Falls Barrow's 0x567f2
// (TrapStonePressurePlate02) has no XPRM, and its model's phantom is a box
// 40 by 40 by 7 half sizes, 7 up, on L_TRIGGER. Before this the server made
// no trigger for it, so nobody ever stepped on it. The plate is drawn, so
// it is sent to people like any other reference.
TEST_CASE("A pressure plate's trigger comes from its model",
          "[primitive][espm][8991]")
{
  const auto stones = Primitive::ModelTriggersOf(
    "Traps\\PressurePlate\\TrapStonePressurePlate02.nif");
  REQUIRE(stones.size() == 1);
  const auto& stone = stones[0];
  CHECK(stone.layer == 12);
  CHECK(stone.shape == Primitive::Shape::Box);
  CHECK(stone.center.z == Catch::Approx(7));
  CHECK(stone.halfSizes.x == Catch::Approx(40));
  CHECK(stone.halfSizes.y == Catch::Approx(40));
  CHECK(stone.halfSizes.z == Catch::Approx(7));
  // Case and the slash do not matter, as in the game's file lookup.
  CHECK(Primitive::ModelTriggersOf(
          "traps/pressureplate/trapstonepressureplate02.NIF")
          .size() == 1);
  CHECK(
    Primitive::ModelTriggersOf("Traps\\SwingingBlade\\TrapBladeSwinging01.nif")
      .empty());
  CHECK(Primitive::ModelTriggersOf("").empty());

  auto& br = GetEspmLoader().GetBrowser();
  const uint32_t plateId = 0x567f2;
  auto refr = espm::Convert<espm::REFR>(br.LookupById(plateId).rec);
  REQUIRE(refr);
  espm::CompressedFieldsCache cache;
  const auto data = refr->GetData(cache);
  REQUIRE(data.loc);
  CHECK_FALSE(data.boundsDiv2);
  auto base = espm::Convert<espm::ACTI>(br.LookupById(data.baseId).rec);
  REQUIRE(base);
  CHECK(base->GetData(cache).model ==
        "Traps\\PressurePlate\\TrapStonePressurePlate02.nif");

  auto& p = GetPartOne();
  auto& plate = p.worldState.GetFormAt<MpObjectReference>(plateId);
  REQUIRE(plate.HasPrimitive());
  CHECK(plate.IsPrimitiveInModel());

  const NiPoint3 rotRad = { data.loc->rotRadians[0], data.loc->rotRadians[1],
                            data.loc->rotRadians[2] };
  const Axes axes = AxesOf(Primitive::RotationOf(rotRad));
  const NiPoint3 pos = plate.GetPos();
  const float s = data.scale;
  // Standing on it: feet at the plate's top, anywhere across it.
  CHECK(plate.IsPointInsidePrimitive(At(pos, axes, 0, 0, 7 * s)));
  CHECK(plate.IsPointInsidePrimitive(At(pos, axes, 36 * s, -36 * s, 2 * s)));
  CHECK(plate.IsPointInsidePrimitive(At(pos, axes, -36 * s, 36 * s, 12 * s)));
  // Beside it, or a step above it.
  CHECK_FALSE(plate.IsPointInsidePrimitive(At(pos, axes, 45 * s, 0, 7 * s)));
  CHECK_FALSE(plate.IsPointInsidePrimitive(At(pos, axes, 0, -45 * s, 7 * s)));
  CHECK_FALSE(plate.IsPointInsidePrimitive(At(pos, axes, 0, 0, 16 * s)));
  CHECK_FALSE(plate.IsPointInsidePrimitive(At(pos, axes, 0, 0, -2 * s)));
}

// A trigger centred away from the reference's origin moves with its turn.
TEST_CASE("A trigger's centre turns with its reference", "[primitive][8991]")
{
  const auto volume =
    Primitive::CreateVolume({ 100, 200, 300 }, { 0, 0, kBoxPi / 2 },
                            { 5, 5, 5 }, Primitive::Shape::Box, { 0, 50, 0 });
  // Turned a quarter around Z, ahead (local +y) is world +x.
  CHECK(volume.center.x == Catch::Approx(150).margin(0.01));
  CHECK(volume.center.y == Catch::Approx(200).margin(0.01));
  CHECK(volume.center.z == Catch::Approx(300).margin(0.01));
  CHECK(Primitive::IsInside({ 150, 200, 300 }, volume));
  CHECK_FALSE(Primitive::IsInside({ 100, 250, 300 }, volume));
}
// THORNSWOOD (Thornswood #8991). The rest of the traps that fire from their
// model: the bear trap's box, the explosive gas sphere and the wooden wall
// trap's convex hull, as List-ModelTriggers.py read them on 21 Dec 2026.
TEST_CASE("Trap models carry boxes, spheres and convex triggers",
          "[primitive][8991]")
{
  const auto bear =
    Primitive::ModelTriggersOf("Traps\\BearTrap\\BearTrap01.nif");
  REQUIRE(bear.size() == 1);
  CHECK(bear[0].shape == Primitive::Shape::Box);
  CHECK(bear[0].halfSizes.x == Catch::Approx(24));
  CHECK(bear[0].center.z == Catch::Approx(13.5));

  const auto gas = Primitive::ModelTriggersOf("Effects\\FXGasTrap01.nif");
  REQUIRE(gas.size() == 1);
  CHECK(gas[0].shape == Primitive::Shape::Sphere);
  CHECK(gas[0].layer == 24);
  const auto gasVolume = Primitive::CreateVolume(
    { 0, 0, 0 }, { 0, 0, 0 }, gas[0].halfSizes, gas[0].shape, gas[0].center);
  CHECK(Primitive::IsInside({ 90, 90, 0 }, gasVolume));
  CHECK_FALSE(Primitive::IsInside({ 100, 100, 0 }, gasVolume));

  // A wall of spikes that swings out of the wall: a wedge 276 long and 256
  // high, about 10 deep at its hinge (x 0) and 104 at its far end, its
  // corners cut.
  const auto wall = Primitive::ModelTriggersOf(
    "Traps\\WallTrap\\WallTrapCW\\WallTrapWooden.nif");
  REQUIRE(wall.size() == 1);
  CHECK(wall[0].shape == Primitive::Shape::Convex);
  CHECK(wall[0].planes.size() == 7);
  const auto at = [&](const Primitive::ModelTrigger& t, const NiPoint3& pos,
                      float turnZ) {
    return Primitive::CreateVolume(pos, { 0, 0, turnZ }, t.halfSizes, t.shape,
                                   t.center, t.planes);
  };
  const auto wallVolume = at(wall[0], { 0, 0, 0 }, 0);
  CHECK(Primitive::IsInside({ -150, 30, 0 }, wallVolume));
  CHECK(Primitive::IsInside({ -250, 90, 0 }, wallVolume));
  // Inside the box around it, outside the wedge: past the sloped face by
  // the hinge.
  CHECK_FALSE(Primitive::IsInside({ -20, 20, 0 }, wallVolume));
  CHECK_FALSE(Primitive::IsInside({ 10, 5, 0 }, wallVolume));
  CHECK_FALSE(Primitive::IsInside({ -150, -10, 0 }, wallVolume));
  CHECK_FALSE(Primitive::IsInside({ -150, 30, 130 }, wallVolume));

  // Drawn at twice the size and turned a quarter around Z: local (x, y)
  // lies at world (y, -x), twice as far.
  const auto big = at(wall[0].Scaled(2), { 1000, 0, 0 }, kBoxPi / 2);
  CHECK(Primitive::IsInside({ 1000 + 60, 300, 0 }, big));
  CHECK(Primitive::IsInside({ 1000 + 60, 300, 240 }, big));
  CHECK_FALSE(Primitive::IsInside({ 1000 + 60, 300, 270 }, big));
  CHECK_FALSE(Primitive::IsInside({ 1000 + 40, 40, 0 }, big));
  CHECK_FALSE(Primitive::IsInside({ 1000 - 60, 300, 0 }, big));
}

// THORNSWOOD (Thornswood #9933). A trigger's own place is its node's written
// again, and it is not added twice. Each of these was off by that until the
// models were read again on 22 Dec 2026.
TEST_CASE("A trap's trigger is where its model is", "[primitive][9933]")
{
  const auto volume = [](std::string_view model) {
    const auto t = Primitive::ModelTriggersOf(model);
    REQUIRE(t.size() == 1);
    return Primitive::CreateVolume({ 0, 0, 0 }, { 0, 0, 0 }, t[0].halfSizes,
                                   t[0].shape, t[0].center, t[0].planes);
  };

  // The rieklings' wall trap stands on its floor, 256 high.
  const auto wall = volume("DLC02\\Traps\\RieklingwallTrap.nif");
  CHECK(Primitive::IsInside({ -100, 25, 10 }, wall));
  CHECK(Primitive::IsInside({ -100, 25, 250 }, wall));
  CHECK_FALSE(Primitive::IsInside({ -100, 25, 300 }, wall));

  // The poison cloud's box is turned a quarter about x: 120 each way in y
  // and 94 in z.
  const auto gas = volume("Effects\\FXPoisonGaswithONOFF.nif");
  CHECK(Primitive::IsInside({ 0, -125, -69 }, gas));
  CHECK_FALSE(Primitive::IsInside({ 0, 125, -69 }, gas));
  CHECK(Primitive::IsInside({ 0, 0, 20 }, gas));
  CHECK_FALSE(Primitive::IsInside({ 0, 0, 40 }, gas));

  // A door's barrier covers the doorway up to 218.
  const auto door = volume("Effects\\FXDA16BarrierDoor.nif");
  CHECK(Primitive::IsInside({ 0, 0, 200 }, door));
}

// A model with a phantom on each of two layers (the oil pool's L_TRIGGER
// box and L_GASTRAP box) gives both, and a reference made from it is
// entered by stepping into either.
TEST_CASE("A model's two triggers both count", "[primitive][8991]")
{
  const auto oil =
    Primitive::ModelTriggersOf("Traps\\OilTrapPuddle01\\OilTrapPuddle01.nif");
  REQUIRE(oil.size() == 2);
  CHECK(oil[0].layer == 12);
  CHECK(oil[1].layer == 24);

  MpObjectReference pool(
    LocationalData{ { 0, 0, 0 }, {}, FormDesc::Tamriel() },
    FormCallbacks::DoNothing(), 0, "ACTI");
  pool.SetModelTriggers(oil);
  CHECK(pool.HasPrimitive());
  CHECK(pool.IsPrimitiveInModel());
  CHECK(pool.IsPointInsidePrimitive({ 0, 0, 2 }));
  // Past the L_TRIGGER box's 64, inside the L_GASTRAP box's 77.
  CHECK(pool.IsPointInsidePrimitive({ 70, 0, 2 }));
  // Above the L_GASTRAP box's 8, inside the L_TRIGGER box's 14.
  CHECK(pool.IsPointInsidePrimitive({ 0, 0, 12 }));
  CHECK_FALSE(pool.IsPointInsidePrimitive({ 70, 0, 12 }));
  CHECK_FALSE(pool.IsPointInsidePrimitive({ 90, 0, 2 }));
}
}
