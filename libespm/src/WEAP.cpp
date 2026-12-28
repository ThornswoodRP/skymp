#include "libespm/WEAP.h"
#include "libespm/RecordHeaderAccess.h"
#include <cstring>

namespace espm {

WEAP::Data WEAP::GetData(
  CompressedFieldsCache& compressedFieldsCache) const noexcept
{
  Data result;
  RecordHeaderAccess::IterateFields(
    this,
    [&](const char* type, uint32_t dataSize, const char* data) {
      if (!std::memcmp(type, "DATA", 4)) {
        result.weapData = reinterpret_cast<const WeapData*>(data);
      } else if (!std::memcmp(type, "DNAM", 4)) {
        result.weapDNAM = reinterpret_cast<const DNAM*>(data);
        if (dataSize >= 0x24) {
          std::memcpy(&result.rangeMax, data + 0x20, sizeof(float));
        }
        if (dataSize >= 0x5c) {
          std::memcpy(&result.resist, data + 0x58, 4);
        }
      } else if (!std::memcmp(type, "CRDT", 4) && dataSize >= 8) {
        std::memcpy(&result.criticalDamage, data, 2);
        std::memcpy(&result.criticalChanceMult, data + 4, 4);
      } else if (!std::memcmp(type, "EITM", 4) && dataSize >= 4) {
        std::memcpy(&result.enchantmentFormId, data, 4);
      } else if (!std::memcmp(type, "EAMT", 4) && dataSize >= 2) {
        std::memcpy(&result.enchantmentCharge, data, 2);
      }
    },
    compressedFieldsCache);
  return result;
}

}
