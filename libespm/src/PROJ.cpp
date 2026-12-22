#include "libespm/PROJ.h"
#include "libespm/RecordHeaderAccess.h"
#include <cstring>

namespace espm {

PROJ::Data PROJ::GetData(
  CompressedFieldsCache& compressedFieldsCache) const noexcept
{
  Data result;
  RecordHeaderAccess::IterateFields(
    this,
    [&](const char* type, uint32_t size, const char* data) {
      if (!std::memcmp(type, "DATA", 4) && size >= 0x10) {
        std::memcpy(&result.speed, data + 0x08, sizeof(result.speed));
        std::memcpy(&result.range, data + 0x0C, sizeof(result.range));
      }
    },
    compressedFieldsCache);
  return result;
}

}
