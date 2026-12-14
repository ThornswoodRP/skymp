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

// THORNSWOOD (Thornswood #9070). A trigger box is its record's half sizes
// along the reference's own axes: ahead is where a person facing the same
// angle looks (MpActor::GetViewDirection), right is ahead turned a quarter
// clockwise. Upstream SkyMP issue 1005 measured the server's boxes about 67
// degrees off: the server built them from degrees read as radians, with the
// two half sizes swapped and turned the other way. A named namespace: the
// unit sources build in batches (cmake/thornswood_unity_build.cmake), so
// the tests sit in it too and nothing of it reaches the next file.
namespace primitive_box_test {
constexpr float kBoxPi = 3.14159265358979f;

struct Axes
{
  NiPoint3 right;
  NiPoint3 ahead;
};

Axes AxesAt(float angleZRadians)
{
  return { { std::cos(angleZRadians), -std::sin(angleZRadians), 0 },
           { std::sin(angleZRadians), std::cos(angleZRadians), 0 } };
}

NiPoint3 At(const NiPoint3& pos, const Axes& axes, float right, float ahead,
            float up)
{
  return pos + axes.right * right + axes.ahead * ahead + NiPoint3(0, 0, up);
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

TEST_CASE("GetPrimitiveVertices", "[primitive][espm]")
{
  auto& br = GetEspmLoader().GetBrowser();
  auto refr = espm::Convert<espm::REFR>(br.LookupById(0xeeb).rec);
  REQUIRE(refr);

  espm::CompressedFieldsCache cache;
  auto data = refr->GetData(cache);
  REQUIRE(data.loc);
  REQUIRE(data.boundsDiv2);
  const NiPoint3 pos(data.loc->pos[0], data.loc->pos[1], data.loc->pos[2]);
  const NiPoint3 half(data.boundsDiv2[0], data.boundsDiv2[1],
                      data.boundsDiv2[2]);

  CHECK(
    SameCorners(Primitive::GetVertices(refr),
                CornersAlongAxes(pos, AxesAt(data.loc->rotRadians[2]), half)));
}

TEST_CASE("IsInsidePrimitive", "[primitive][espm]")
{
  auto& br = GetEspmLoader().GetBrowser();
  auto refr = espm::Convert<espm::REFR>(br.LookupById(0xeeb).rec);
  REQUIRE(refr);

  espm::CompressedFieldsCache cache;
  auto data = refr->GetData(cache);
  const NiPoint3 pos(data.loc->pos[0], data.loc->pos[1], data.loc->pos[2]);
  const NiPoint3 half(data.boundsDiv2[0], data.boundsDiv2[1],
                      data.boundsDiv2[2]);
  const Axes axes = AxesAt(data.loc->rotRadians[2]);
  const auto proc =
    Primitive::CreateGeoPolygonProc(Primitive::GetVertices(refr));

  CHECK(
    Primitive::IsInside(At(pos, axes, half.x * 0.9f, half.y * 0.9f, 0), proc));
  CHECK_FALSE(Primitive::IsInside(
    At(pos, axes, half.x * 1.1f + 1.f, half.y * 0.5f, 0), proc));
  CHECK_FALSE(Primitive::IsInside(
    At(pos, axes, half.x * 0.5f, half.y * 1.1f + 1.f, 0), proc));
}

// A measured cell: the trigger boxes of Shroud Hearth Barrow (the second
// trigger of #8792), read as the server places them, match their records.
TEST_CASE("Shroud Hearth's trigger box matches its record",
          "[primitive][espm][9070]")
{
  auto& p = GetPartOne();
  auto& br = GetEspmLoader().GetBrowser();
  const uint32_t triggerId = 0x6f84f;

  auto refr = espm::Convert<espm::REFR>(br.LookupById(triggerId).rec);
  REQUIRE(refr);
  espm::CompressedFieldsCache cache;
  auto data = refr->GetData(cache);
  REQUIRE(data.loc);
  REQUIRE(data.boundsDiv2);
  const NiPoint3 half(data.boundsDiv2[0], data.boundsDiv2[1],
                      data.boundsDiv2[2]);
  UNSCOPED_INFO("record pos "
                << data.loc->pos[0] << ", " << data.loc->pos[1] << ", "
                << data.loc->pos[2] << " rot " << data.loc->rotRadians[0]
                << ", " << data.loc->rotRadians[1] << ", "
                << data.loc->rotRadians[2] << " half " << half.x << ", "
                << half.y << ", " << half.z);
  // The box turns around Z only; this one is not tilted.
  CHECK(std::abs(data.loc->rotRadians[0]) < 0.001f);
  CHECK(std::abs(data.loc->rotRadians[1]) < 0.001f);

  auto& trigger = p.worldState.GetFormAt<MpObjectReference>(triggerId);
  REQUIRE(trigger.HasPrimitive());
  CHECK((trigger.GetPos() -
         NiPoint3(data.loc->pos[0], data.loc->pos[1], data.loc->pos[2]))
          .Length() < 0.01f);

  CheckBox(trigger, AxesAt(data.loc->rotRadians[2]), half);
}

// How many placed boxes in the loaded plugins are tilted around X or Y,
// which the box does not turn by. Printed for the record on #9070.
TEST_CASE("Count tilted trigger boxes", "[primitive][espm][9070]")
{
  auto& br = GetEspmLoader().GetBrowser();
  espm::CompressedFieldsCache cache;
  size_t boxes = 0;
  size_t tilted = 0;
  for (auto list : br.GetRecordsByType("REFR")) {
    for (auto record : *list) {
      auto refr = espm::Convert<espm::REFR>(record);
      if (!refr) {
        continue;
      }
      auto data = refr->GetData(cache);
      if (!data.boundsDiv2 || !data.loc) {
        continue;
      }
      ++boxes;
      if (std::abs(data.loc->rotRadians[0]) > 0.01f ||
          std::abs(data.loc->rotRadians[1]) > 0.01f) {
        ++tilted;
      }
    }
  }
  WARN("Thornswood #9070: " << boxes << " placed boxes, " << tilted
                            << " tilted around X or Y");
  CHECK(boxes > 0);
}
}
