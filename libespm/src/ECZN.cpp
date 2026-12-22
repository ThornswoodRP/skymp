#include "libespm/ECZN.h"
#include "libespm/RecordHeaderAccess.h"
#include <cstring>

namespace espm {

ECZN::Data ECZN::GetData(CompressedFieldsCache& cache) const noexcept
{
  Data result;
  RecordHeaderAccess::IterateFields(
    this,
    [&](const char* type, uint32_t size, const char* data) {
      // The owner and the location, 4 bytes each, the rank, the lowest
      // level, the flags and the highest level. Two of Skyrim.esm's 280
      // zones end after the location and name no level.
      if (!std::memcmp(type, "DATA", 4) && size >= 12) {
        result.minLevel = static_cast<int8_t>(data[9]);
        result.maxLevel = static_cast<int8_t>(data[11]);
      }
    },
    cache);
  return result;
}

}
