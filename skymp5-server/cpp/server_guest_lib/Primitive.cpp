#include "Primitive.h"
#include "GeoPolygon.h"
#include "GeoPolygonProc.h"
#include <cmath>

std::vector<NiPoint3> Primitive::GetVertices(NiPoint3 pos, NiPoint3 rotRad,
                                             NiPoint3 boundsDiv2)
{
  // THORNSWOOD (Thornswood #9070). A box is its record's half sizes along
  // the reference's own axes, turned the way the game turns every
  // reference: +y ahead at (sin z, cos z), +x to its right at
  // (cos z, -sin z), as Explosions::DistanceToModel reads a model's bounds.
  // The old corners put the x half size on the y axis and turned the other
  // way, a mirror of the real box across the line at 45 degrees.
  const float cosine = std::cos(rotRad.z);
  const float sine = std::sin(rotRad.z);

  std::vector<NiPoint3> res;
  res.reserve(8);
  for (auto zk : { -1, 1 })
    for (auto yk : { 1, -1 })
      for (auto xk : { 1, -1 }) {
        const float localX = xk * yk * boundsDiv2[0];
        const float localY = yk * boundsDiv2[1];
        auto p = pos;
        p.x += localX * cosine + localY * sine;
        p.y += -localX * sine + localY * cosine;
        p.z += zk * boundsDiv2[2];
        res.push_back(p);
      }

  return res;
}

std::vector<NiPoint3> Primitive::GetVertices(const espm::REFR* refr)
{
  espm::CompressedFieldsCache dummyCache;

  auto data = refr->GetData(dummyCache);
  NiPoint3 pos = { data.loc->pos[0], data.loc->pos[1], data.loc->pos[2] };
  NiPoint3 rotRad = { data.loc->rotRadians[0], data.loc->rotRadians[1],
                      data.loc->rotRadians[2] };
  NiPoint3 boundsDiv2 = { data.boundsDiv2[0], data.boundsDiv2[1],
                          data.boundsDiv2[2] };
  return GetVertices(pos, rotRad, boundsDiv2);
}

GeoProc::GeoPolygonProc Primitive::CreateGeoPolygonProc(
  const std::vector<NiPoint3>& vertices)
{
  static_assert(sizeof(NiPoint3) == sizeof(GeoProc::GeoPoint));

  GeoProc::GeoPolygon polygonObj = GeoProc::GeoPolygon(
    reinterpret_cast<const std::vector<GeoProc::GeoPoint>&>(vertices));
  return GeoProc::GeoPolygonProc(polygonObj);
}

bool Primitive::IsInside(const NiPoint3& point,
                         const GeoProc::GeoPolygonProc& procObj)
{
  return const_cast<GeoProc::GeoPolygonProc&>(procObj).PointInside3DPolygon(
    point.x, point.y, point.z);
}
