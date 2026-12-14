#include "libespm/COLL.h"
#include "libespm/RecordHeaderAccess.h"
#include <cstring>

namespace espm {

COLL::Data COLL::GetData(
  CompressedFieldsCache& compressedFieldsCache) const noexcept
{
  Data result;
  RecordHeaderAccess::IterateFields(
    this,
    [&](const char* type, uint32_t size, const char* data) {
      if (!std::memcmp(type, "BNAM", 4) && size >= 4) {
        result.index = *reinterpret_cast<const uint32_t*>(data);
      } else if (!std::memcmp(type, "GNAM", 4) && size >= 4) {
        result.flags = *reinterpret_cast<const uint32_t*>(data);
      } else if (!std::memcmp(type, "CNAM", 4)) {
        const auto* ids = reinterpret_cast<const uint32_t*>(data);
        result.collidesWith.assign(ids, ids + size / 4);
      }
    },
    compressedFieldsCache);
  return result;
}

}
