#include "libespm/ObjectBounds.h"
#include "libespm/RecordHeaderAccess.h"
#include <cstring>

namespace espm {

std::optional<ObjectBounds> GetObjectBounds(
  const RecordHeader* rec, CompressedFieldsCache& compressedFieldsCache)
{
  std::optional<ObjectBounds> result;
  if (!rec) {
    return result;
  }
  RecordHeaderAccess::IterateFields(
    rec,
    [&](const char* type, uint32_t size, const char* data) {
      if (!result && !std::memcmp(type, "OBND", 4) &&
          size >= sizeof(ObjectBounds)) {
        ObjectBounds bounds;
        std::memcpy(&bounds, data, sizeof(ObjectBounds));
        result = bounds;
      }
    },
    compressedFieldsCache);
  return result;
}

}
