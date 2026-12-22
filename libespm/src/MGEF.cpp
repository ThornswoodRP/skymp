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
        if (size >= 0x8C) {
          std::memcpy(&result.perkToApply, data + 0x88,
                      sizeof(result.perkToApply));
        }
      }
    },
    compressedFieldsCache);

  return result;
}

}
