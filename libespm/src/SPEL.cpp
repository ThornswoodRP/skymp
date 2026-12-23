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
      }
    },
    compressedFieldsCache);
  result.effects = ReadEffects(*this, compressedFieldsCache);
  return result;
}

std::vector<SPEL::Effect> SPEL::ReadEffects(
  const RecordHeader& record,
  CompressedFieldsCache& compressedFieldsCache) noexcept
{
  std::vector<Effect> effects;
  RecordHeaderAccess::IterateFields(
    &record,
    [&](const char* type, uint32_t dataSize, const char* data) {
      if (!std::memcmp(type, "EFID", 4) && dataSize >= sizeof(uint32_t)) {
        effects.emplace_back();
        std::memcpy(&effects.back().effectFormId, data,
                    sizeof(uint32_t));
      } else if (!effects.empty() && !std::memcmp(type, "EFIT", 4) &&
                 dataSize >= sizeof(EFIT)) {
        effects.back().effectItem = reinterpret_cast<const EFIT*>(data);
      } else if (!effects.empty() && !std::memcmp(type, "CTDA", 4)) {
        auto& effect = effects.back();
        if (dataSize < sizeof(CTDA)) {
          effect.validConditions = false;
          return;
        }
        ConditionRecord condition;
        std::memcpy(&condition.ctda, data, sizeof(CTDA));
        effect.conditions.push_back(std::move(condition));
      } else if (!effects.empty() &&
                 !effects.back().conditions.empty()) {
        auto& condition = effects.back().conditions.back();
        if (!std::memcmp(type, "CIS1", 4)) {
          condition.firstStringParameter.assign(data, strnlen(data, dataSize));
        } else if (!std::memcmp(type, "CIS2", 4)) {
          condition.secondStringParameter.assign(data, strnlen(data, dataSize));
        }
      }
    },
    compressedFieldsCache);
  return effects;
}

}
