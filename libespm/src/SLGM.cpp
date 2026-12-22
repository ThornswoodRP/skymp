#include "libespm/SLGM.h"
#include "libespm/CompressedFieldsCache.h"
#include "libespm/RecordHeaderAccess.h"

namespace espm {

SLGM::Data SLGM::GetData(CompressedFieldsCache& cache) const
{
  Data res;
  RecordHeaderAccess::IterateFields(
    this,
    [&](const char* type, uint32_t size, const char* data) {
      if (!std::memcmp(type, "DATA", 4)) {
        res.weight = *reinterpret_cast<const float*>(data + 0x4);
      } else if (!std::memcmp(type, "SOUL", 4) && size >= 1) {
        res.soul = static_cast<uint8_t>(data[0]);
      } else if (!std::memcmp(type, "SLCP", 4) && size >= 1) {
        res.capacity = static_cast<uint8_t>(data[0]);
      } else if (!std::memcmp(type, "NAM0", 4) && size >= 4) {
        std::memcpy(&res.filled, data, 4);
      }
    },
    cache);
  return res;
}

}
