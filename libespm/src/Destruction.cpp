#include "libespm/Destruction.h"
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

DestructionData GetDestructionData(
  const RecordHeader* rec, CompressedFieldsCache& compressedFieldsCache)
{
  DestructionData result;
  if (!rec) {
    return result;
  }
  DestructionStage* open = nullptr;
  RecordHeaderAccess::IterateFields(
    rec,
    [&](const char* type, uint32_t size, const char* data) {
      if (!std::memcmp(type, "DEST", 4)) {
        result.present = true;
        result.health = ReadAt<int32_t>(data, size, 0);
        result.count = ReadAt<uint8_t>(data, size, 4);
        result.flags = ReadAt<uint8_t>(data, size, 5);
      } else if (!std::memcmp(type, "DSTD", 4)) {
        if (!result.present) {
          return;
        }
        DestructionStage stage;
        stage.healthPercent = ReadAt<uint8_t>(data, size, 0);
        stage.index = ReadAt<uint8_t>(data, size, 1);
        stage.modelDamageStage = ReadAt<uint8_t>(data, size, 2);
        stage.flags = ReadAt<uint8_t>(data, size, 3);
        stage.selfDamagePerSecond = ReadAt<int32_t>(data, size, 4);
        stage.explosion = ReadAt<uint32_t>(data, size, 8);
        stage.debris = ReadAt<uint32_t>(data, size, 12);
        stage.debrisCount = ReadAt<int32_t>(data, size, 16);
        result.stages.push_back(std::move(stage));
        open = &result.stages.back();
      } else if (!std::memcmp(type, "DMDL", 4)) {
        if (open && size > 0) {
          open->model.assign(data, strnlen(data, size));
        }
      } else if (!std::memcmp(type, "DSTF", 4)) {
        open = nullptr;
      }
    },
    compressedFieldsCache);
  return result;
}

}
