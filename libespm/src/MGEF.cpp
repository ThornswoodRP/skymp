#include "libespm/MGEF.h"
#include "libespm/RecordHeaderAccess.h"
#include <cstring>
#include <type_traits>

namespace espm {

MGEF::Data MGEF::GetData(
  CompressedFieldsCache& compressedFieldsCache) const noexcept
{
  Data result;
  RecordHeaderAccess::IterateFields(
    this,
    [&](const char* type, uint32_t size, const char* data) {
      if (!std::memcmp(type, "DATA", 4) && size >= 0x48) {
        std::memcpy(&result.associatedFormId, data + 0x08,
                    sizeof(result.associatedFormId));
        std::memcpy(&result.data.baseCost, data + 0x04,
                    sizeof(result.data.baseCost));
        result.data.flags = *reinterpret_cast<const Flags*>(data);
        result.data.effectType = EffectType{
          *reinterpret_cast<const std::underlying_type_t<EffectType>*>(data +
                                                                       0x40)
        };
        result.data.primaryAV = ActorValue(
          *reinterpret_cast<const std::underlying_type_t<ActorValue>*>(data +
                                                                       0x44));
        result.data.magicSkill = ActorValue(
          *reinterpret_cast<const std::underlying_type_t<ActorValue>*>(data +
                                                                       0x0C));
        result.data.resistValue = ActorValue(
          *reinterpret_cast<const std::underlying_type_t<ActorValue>*>(data +
                                                                       0x10));
        std::memcpy(&result.data.secondAVWeight, data + 0x3C,
                    sizeof(result.data.secondAVWeight));
        if (size >= 0x5C) {
          result.data.secondAV = ActorValue(
            *reinterpret_cast<const std::underlying_type_t<ActorValue>*>(
              data + 0x58));
        }
        if (size >= 0x4C) {
          std::memcpy(&result.projectile, data + 0x48,
                      sizeof(result.projectile));
        }
        if (size >= 0x50) {
          std::memcpy(&result.explosion, data + 0x4C,
                      sizeof(result.explosion));
        }
        if (size >= 0x8C) {
          std::memcpy(&result.perkToApply, data + 0x88,
                      sizeof(result.perkToApply));
        }
      } else if (!std::memcmp(type, "CTDA", 4)) {
        if (size < sizeof(CTDA)) {
          result.validConditions = false;
          return;
        }
        ConditionRecord condition;
        std::memcpy(&condition.ctda, data, sizeof(CTDA));
        result.conditions.push_back(std::move(condition));
      }
    },
    compressedFieldsCache);

  return result;
}

}
