#include "libespm/SPEL.h"
#include "libespm/RecordHeaderAccess.h"
#include <cstring>

namespace espm {

SPEL::Data SPEL::GetData(
  CompressedFieldsCache& compressedFieldsCache) const noexcept
{
  Data result;
  RecordHeaderAccess::IterateFields(
    this,
    [&](const char* type, uint32_t dataSize, const char* data) {
      if (!std::memcmp(type, "SPIT", 4) && dataSize >= sizeof(SPITData)) {
        result.spellItem = reinterpret_cast<const SPITData*>(data);
      } else if (!std::memcmp(type, "EFID", 4) && dataSize >= sizeof(uint32_t)) {
        result.effects.emplace_back();
        std::memcpy(&result.effects.back().effectFormId, data,
                    sizeof(uint32_t));
      } else if (!result.effects.empty() && !std::memcmp(type, "EFIT", 4) &&
                 dataSize >= sizeof(EFIT)) {
        result.effects.back().effectItem = reinterpret_cast<const EFIT*>(data);
      } else if (!result.effects.empty() && !std::memcmp(type, "CTDA", 4)) {
        auto& effect = result.effects.back();
        if (dataSize < sizeof(CTDA)) {
          effect.validConditions = false;
          return;
        }
        ConditionRecord condition;
        std::memcpy(&condition.ctda, data, sizeof(CTDA));
        effect.conditions.push_back(std::move(condition));
      } else if (!result.effects.empty() &&
                 !result.effects.back().conditions.empty()) {
        auto& condition = result.effects.back().conditions.back();
        if (!std::memcmp(type, "CIS1", 4)) {
          condition.firstStringParameter.assign(data, strnlen(data, dataSize));
        } else if (!std::memcmp(type, "CIS2", 4)) {
          condition.secondStringParameter.assign(data, strnlen(data, dataSize));
        }
      }
    },
    compressedFieldsCache);
  return result;
}

}
