#include "Primitive.h"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <map>
#include <string>

std::array<std::array<float, 3>, 3> Primitive::RotationOf(
  const NiPoint3& rotRad)
{
  // THORNSWOOD (Thornswood #9076). SkyrimSE.exe 1.6.1170, id 70221: three
  // matrices from sin and cos of each angle (id 109629 gives sin, cos),
  //   X = [1 0 0; 0 cx sx; 0 -sx cx]
  //   Y = [cy 0 -sy; 0 1 0; sy 0 cy]
  //   Z = [cz sz 0; -sz cz 0; 0 0 1]
  // multiplied as X * (Y * Z) by NiMatrix33::Multiply (id 14189) and written
  // to the 3D's local rotation. Turned by Z alone, ahead (local +y) goes to
  // (sin z, cos z), where MpActor::GetViewDirection says a person looks.
  const float sx = std::sin(rotRad.x), cx = std::cos(rotRad.x);
  const float sy = std::sin(rotRad.y), cy = std::cos(rotRad.y);
  const float sz = std::sin(rotRad.z), cz = std::cos(rotRad.z);

  const float x[3][3] = { { 1, 0, 0 }, { 0, cx, sx }, { 0, -sx, cx } };
  const float y[3][3] = { { cy, 0, -sy }, { 0, 1, 0 }, { sy, 0, cy } };
  const float z[3][3] = { { cz, sz, 0 }, { -sz, cz, 0 }, { 0, 0, 1 } };

  float yz[3][3];
  for (int i = 0; i < 3; ++i)
    for (int j = 0; j < 3; ++j) {
      yz[i][j] = 0;
      for (int k = 0; k < 3; ++k)
        yz[i][j] += y[i][k] * z[k][j];
    }

  std::array<std::array<float, 3>, 3> res{};
  for (int i = 0; i < 3; ++i)
    for (int j = 0; j < 3; ++j)
      for (int k = 0; k < 3; ++k)
        res[i][j] += x[i][k] * yz[k][j];
  return res;
}

Primitive::Volume Primitive::CreateVolume(const NiPoint3& pos,
                                          const NiPoint3& rotRad,
                                          const NiPoint3& boundsDiv2,
                                          Shape shape,
                                          const NiPoint3& localCenter)
{
  Volume volume;
  volume.rotation = RotationOf(rotRad);
  volume.center = pos;
  const auto& r = volume.rotation;
  for (int i = 0; i < 3; ++i) {
    volume.center[i] += r[i][0] * localCenter.x + r[i][1] * localCenter.y +
      r[i][2] * localCenter.z;
  }
  volume.halfSizes = boundsDiv2;
  volume.shape = shape;
  return volume;
}

Primitive::Volume Primitive::CreateVolume(const espm::REFR* refr)
{
  espm::CompressedFieldsCache dummyCache;

  auto data = refr->GetData(dummyCache);
  NiPoint3 pos = { data.loc->pos[0], data.loc->pos[1], data.loc->pos[2] };
  NiPoint3 rotRad = { data.loc->rotRadians[0], data.loc->rotRadians[1],
                      data.loc->rotRadians[2] };
  NiPoint3 boundsDiv2 = { data.boundsDiv2[0], data.boundsDiv2[1],
                          data.boundsDiv2[2] };
  return CreateVolume(pos, rotRad, boundsDiv2,
                      static_cast<Shape>(data.primitiveType));
}

std::vector<NiPoint3> Primitive::GetVertices(const Volume& volume)
{
  const auto& r = volume.rotation;
  const auto& h = volume.halfSizes;
  std::vector<NiPoint3> res;
  res.reserve(8);
  for (auto zk : { -1.f, 1.f })
    for (auto yk : { 1.f, -1.f })
      for (auto xk : { 1.f, -1.f }) {
        const float local[3] = { xk * yk * h.x, yk * h.y, zk * h.z };
        NiPoint3 p = volume.center;
        for (int i = 0; i < 3; ++i) {
          p[i] += r[i][0] * local[0] + r[i][1] * local[1] + r[i][2] * local[2];
        }
        res.push_back(p);
      }
  return res;
}

bool Primitive::IsInside(const NiPoint3& point, const Volume& volume)
{
  const NiPoint3 offset = point - volume.center;
  const auto& h = volume.halfSizes;

  if (volume.shape == Shape::Sphere) {
    // A sphere's XPRM holds its radius three times.
    return offset.SqrLength() <= h.x * h.x;
  }

  // A box; a plane or a line is taken as the box of its bounds. The point
  // in the reference's own axes is the rotation's transpose times the
  // offset.
  const auto& r = volume.rotation;
  float local[3];
  for (int j = 0; j < 3; ++j) {
    local[j] = r[0][j] * offset.x + r[1][j] * offset.y + r[2][j] * offset.z;
  }
  return std::abs(local[0]) <= h.x && std::abs(local[1]) <= h.y &&
    std::abs(local[2]) <= h.z;
}

std::set<uint32_t> Primitive::PersonTriggerLayers(
  const espm::CombineBrowser& browser)
{
  struct Layer
  {
    uint32_t index = 0;
    uint32_t flags = 0;
    std::vector<uint32_t> collidesWith;
  };
  espm::CompressedFieldsCache cache;
  std::map<uint32_t, Layer> layers; // by global form id
  for (const auto& lookup : browser.GetDistinctRecordsByType("COLL")) {
    const auto* coll = espm::Convert<espm::COLL>(lookup.rec);
    if (!coll) {
      continue;
    }
    const auto data = coll->GetData(cache);
    Layer layer{ data.index, data.flags, {} };
    for (auto id : data.collidesWith) {
      layer.collidesWith.push_back(lookup.ToGlobalId(id));
    }
    layers[lookup.ToGlobalId(coll->GetId())] = std::move(layer);
  }

  const auto charController =
    std::find_if(layers.begin(), layers.end(), [](const auto& entry) {
      return entry.second.index == kCharControllerLayer;
    });
  if (charController == layers.end()) {
    return {};
  }
  const auto& ccList = charController->second.collidesWith;

  std::set<uint32_t> res;
  for (const auto& [id, layer] : layers) {
    if (!(layer.flags & espm::COLL::TriggerVolume)) {
      continue;
    }
    const bool listsCc =
      std::count(layer.collidesWith.begin(), layer.collidesWith.end(),
                 charController->first) > 0;
    const bool ccListsIt = std::count(ccList.begin(), ccList.end(), id) > 0;
    if (listsCc || ccListsIt) {
      res.insert(layer.index);
    }
  }
  return res;
}

bool Primitive::FiresForPeople(const espm::Type& baseType,
                               const std::optional<uint32_t>& xtriLayer,
                               const std::set<uint32_t>& personTriggerLayers)
{
  if (!(baseType == "ACTI")) {
    return false;
  }
  return personTriggerLayers.count(xtriLayer.value_or(kDefaultLayer)) > 0;
}

std::optional<Primitive::ModelTrigger> Primitive::ModelTriggerOf(
  std::string_view model)
{
  // THORNSWOOD (Thornswood #8991). Read from the game's own models with
  // Thornswood's List-ModelNodes.py on 21 Dec 2026: each phantom's layer
  // (12, L_TRIGGER), its bhkTransformShape's translation and its
  // bhkBoxShape's half extents, in Skyrim's units. Every phantom read sits
  // on the model's root node with no turn of its own.
  struct Entry
  {
    const char* model;
    ModelTrigger trigger;
  };
  static const Entry kTable[] = {
    { "traps\\pressureplate\\trapstonepressureplate01.nif",
      { { 0, 0, 7 }, { 21, 30, 7 }, 12 } },
    { "traps\\pressureplate\\trapstonepressureplate02.nif",
      { { 0, 0, 7 }, { 40, 40, 7 }, 12 } },
    { "traps\\bonealarm01\\trapbonealarmhavok01.nif",
      { { 0, 0, 29.2f }, { 122.5f, 3, 6 }, 12 } },
    { "traps\\pressureplatefire\\nortrapfireplate01.nif",
      { { 0, 0, 7 }, { 64, 64, 7 }, 12 } },
    { "traps\\pressureplatedwe\\trappressureplatedwe01.nif",
      { { 0, 0, 7 }, { 30, 30, 7 }, 12 } },
    { "traps\\pressureplatemetal\\trappressureplatemetal01.nif",
      { { 0, 0, 7 }, { 30, 30, 7 }, 12 } },
    { "traps\\skypressureplate01\\trappressureplateskyhaven01.nif",
      { { 0, 0, 7 }, { 30, 30, 7 }, 12 } },
    { "traps\\skypressureplate02\\trappressureplateskyhaven02.nif",
      { { 0, 0, 7 }, { 30, 30, 7 }, 12 } },
    { "traps\\skypressureplate03\\trappressureplateskyhaven03.nif",
      { { 0, 0, 7 }, { 30, 30, 7 }, 12 } },
    { "traps\\skypressureplate04\\trappressureplateskyhaven04.nif",
      { { 0, 0, 7 }, { 30, 30, 7 }, 12 } },
    { "traps\\tripwire\\traptripwire01.nif",
      { { 0, 0, 16 }, { 81, 3, 3 }, 12 } },
  };

  std::string key(model);
  for (auto& ch : key) {
    ch = ch == '/'
      ? '\\'
      : static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
  }
  for (const auto& entry : kTable) {
    if (key == entry.model) {
      return entry.trigger;
    }
  }
  return std::nullopt;
}
