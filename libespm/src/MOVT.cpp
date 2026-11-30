#include "libespm/MOVT.h"
#include "libespm/RecordHeaderAccess.h"
#include <cstring>

namespace espm {

MOVT::Data MOVT::GetData(
  CompressedFieldsCache& compressedFieldsCache) const noexcept
{
  Data result;
  RecordHeaderAccess::IterateFields(
    this,
    [&](const char* type, uint32_t size, const char* data) {
      if (!std::memcmp(type, "SPED", 4) && size >= 24) {
        std::memcpy(&result.forwardWalk, data + 16, 4);
        std::memcpy(&result.forwardRun, data + 20, 4);
      }
    },
    compressedFieldsCache);
  return result;
}

}
