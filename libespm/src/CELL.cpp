#include "libespm/CELL.h"
#include "libespm/RecordHeaderAccess.h"

namespace espm {

CELL::Data CELL::GetData(CompressedFieldsCache& cache) const noexcept
{
  Data result;
  RecordHeaderAccess::IterateFields(
    this,
    [&](const char* type, uint32_t size, const char* data) {
      if (!std::memcmp(type, "DATA", 4)) {
        if (size >= 1) {
          result.flags = static_cast<uint8_t>(data[0]);
          if (size >= 2) result.flags |= static_cast<uint16_t>(static_cast<uint8_t>(data[1])) << 8;
        }
      } else if (!std::memcmp(type, "XLCN", 4) && size >= 4) {
        result.locationId = *reinterpret_cast<const uint32_t*>(data);
      } else if (!std::memcmp(type, "XCLC", 4) && size >= 8) {
        result.hasGrid = true;
        result.gridX = *reinterpret_cast<const int32_t*>(data);
        result.gridY = *reinterpret_cast<const int32_t*>(data + 4);
      } else if (!std::memcmp(type, "XOWN", 4) && size >= 4) {
        result.ownerId = *reinterpret_cast<const uint32_t*>(data);
      } else if (!std::memcmp(type, "XEZN", 4) && size >= 4) {
        result.encounterZoneId = *reinterpret_cast<const uint32_t*>(data);
      }
    },
    cache);
  return result;
}

}
