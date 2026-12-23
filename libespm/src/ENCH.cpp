#include "libespm/ENCH.h"
#include "libespm/RecordHeaderAccess.h"
#include <cstring>

namespace espm {

ENCH::Data ENCH::GetData(CompressedFieldsCache& compressedFieldsCache) const
{
  Data result;
  RecordHeaderAccess::IterateFields(
    this,
    [&](const char* type, uint32_t dataSize, const char* data) {
      if (!std::memcmp(type, "ENIT", 4) && dataSize >= sizeof(ENITData)) {
        result.enchantmentItem = reinterpret_cast<const ENITData*>(data);
      }
    },
    compressedFieldsCache);
  result.effects = Effects(this).GetData(compressedFieldsCache).effects;
  return result;
}

}
