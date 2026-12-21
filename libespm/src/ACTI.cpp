#include "libespm/ACTI.h"
#include "libespm/RecordHeaderAccess.h"
#include <cstring>

namespace espm {

ACTI::Data ACTI::GetData(
  CompressedFieldsCache& compressedFieldsCache) const noexcept
{
  Data result;
  GetScriptData(&result.scriptData, compressedFieldsCache);
  RecordHeaderAccess::IterateFields(
    this,
    [&](const char* type, uint32_t size, const char* data) {
      if (!std::memcmp(type, "MODL", 4) && size > 0) {
        result.model.assign(data, strnlen(data, size));
      }
    },
    compressedFieldsCache);
  return result;
}

}
