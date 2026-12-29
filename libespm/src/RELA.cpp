#include "libespm/RELA.h"
#include "libespm/RecordHeaderAccess.h"
#include <cstring>

namespace espm {

RELA::Data RELA::GetData(
  CompressedFieldsCache& compressedFieldsCache) const noexcept
{
  Data result;
  RecordHeaderAccess::IterateFields(
    this,
    [&](const char* type, uint32_t size, const char* data) {
      if (!std::memcmp(type, "DATA", 4) && size >= 10) {
        uint16_t level = 0;
        std::memcpy(&result.parentId, data, 4);
        std::memcpy(&result.childId, data + 4, 4);
        std::memcpy(&level, data + 8, 2);
        result.rank = 4 - static_cast<int32_t>(level);
      }
    },
    compressedFieldsCache);
  return result;
}

}
