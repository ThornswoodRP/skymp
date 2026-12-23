#include "libespm/EXPL.h"
#include "libespm/RecordHeaderAccess.h"
#include <cstring>

namespace espm {

namespace {
template <class T>
T ReadAt(const char* data, uint32_t size, uint32_t offset)
{
  T value{};
  if (offset + sizeof(T) <= size) {
    std::memcpy(&value, data + offset, sizeof(T));
  }
  return value;
}
}

EXPL::Data EXPL::GetData(
  CompressedFieldsCache& compressedFieldsCache) const noexcept
{
  Data result;
  RecordHeaderAccess::IterateFields(
    this,
    [&](const char* type, uint32_t size, const char* data) {
      if (!std::memcmp(type, "EDID", 4)) {
        result.editorId = data;
      } else if (!std::memcmp(type, "EITM", 4)) {
        result.enchantment = ReadAt<uint32_t>(data, size, 0);
      } else if (!std::memcmp(type, "DATA", 4)) {
        // Light, two sounds, impact data set, placed object, spawn
        // projectile, then force, damage, radius, image space radius,
        // vertical offset and the flags. Later versions add more after.
        result.dataSize = size;
        result.light = ReadAt<uint32_t>(data, size, 0);
        result.impactDataSet = ReadAt<uint32_t>(data, size, 12);
        result.placedObject = ReadAt<uint32_t>(data, size, 16);
        result.spawnProjectile = ReadAt<uint32_t>(data, size, 20);
        result.force = ReadAt<float>(data, size, 24);
        result.damage = ReadAt<float>(data, size, 28);
        result.radius = ReadAt<float>(data, size, 32);
        result.imageSpaceRadius = ReadAt<float>(data, size, 36);
        result.verticalOffsetMult = ReadAt<float>(data, size, 40);
        result.flags = ReadAt<uint32_t>(data, size, 44);
      }
    },
    compressedFieldsCache);
  return result;
}

}
