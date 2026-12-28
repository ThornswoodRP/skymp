#include "libespm/NPC_.h"
#include "libespm/RecordHeaderAccess.h"
#include "libespm/Utils.h"
#include <cstring>

namespace espm {

NPC_::Data NPC_::GetData(
  CompressedFieldsCache& compressedFieldsCache) const noexcept
{
  Data result;
  RecordHeaderAccess::IterateFields(
    this,
    [&](const char* type, uint32_t dataSize, const char* data) {
      if (!std::memcmp(type, "DOFT", 4)) {
        result.defaultOutfitId = *reinterpret_cast<const uint32_t*>(data);
      } else if (!std::memcmp(type, "SOFT", 4)) {
        result.sleepOutfitId = *reinterpret_cast<const uint32_t*>(data);
      } else if (!std::memcmp(type, "SNAM", 4)) {
        if (dataSize < 5) return;
        uint32_t formId = *reinterpret_cast<const uint32_t*>(data);
        int8_t rank = *reinterpret_cast<const int8_t*>(data + 4);

        result.factions.push_back({ formId, rank });
      } else if (!std::memcmp(type, "ACBS", 4)) {
        const uint32_t flags = *reinterpret_cast<const uint32_t*>(data);

        result.isFemale = !!(flags & 0x1);
        result.isEssential = !!(flags & 0x2);
        result.isUnique = !!(flags & 0x20);
        result.isProtected = !!(flags & 0x800);
        result.magickaOffset = *reinterpret_cast<const int16_t*>(data + 4);
        result.staminaOffset = *reinterpret_cast<const int16_t*>(data + 6);
        result.healthOffset = *reinterpret_cast<const int16_t*>(data + 20);
        result.templateDataFlags =
          *reinterpret_cast<const uint16_t*>(data + 18);
        result.autoCalcStats = !!(flags & 0x10);
        result.pcLevelMult = !!(flags & 0x80);
        std::memcpy(&result.level, data + 8, 2);
        std::memcpy(&result.calcMinLevel, data + 10, 2);
        std::memcpy(&result.calcMaxLevel, data + 12, 2);

      } else if (!std::memcmp(type, "RNAM", 4)) {
        result.race = *reinterpret_cast<const uint32_t*>(data);
      } else if (!std::memcmp(type, "OBND", 4)) {
        if (const auto objectBounds =
              reinterpret_cast<const ObjectBounds*>(data)) {
          result.objectBounds = *objectBounds;
        }
      } else if (!std::memcmp(type, "SPLO", 4)) {
        result.spells.emplace(*reinterpret_cast<const uint32_t*>(data));
      } else if (!std::memcmp(type, "TPLT", 4)) {
        result.baseTemplate = (*reinterpret_cast<const uint32_t*>(data));
      } else if (!std::memcmp(type, "DNAM", 4)) {
        if (dataSize >= Data::kSkillCount * 2) {
          result.hasSkills = true;
          std::memcpy(result.skillValues.data(), data, Data::kSkillCount);
          std::memcpy(result.skillOffsets.data(), data + Data::kSkillCount,
                      Data::kSkillCount);
        }
        if (dataSize >= Data::kSkillCount * 2 + 6) {
          const char* const values = data + Data::kSkillCount * 2;
          result.hasWorkedOutValues = true;
          std::memcpy(&result.workedOutHealth, values, 2);
          std::memcpy(&result.workedOutMagicka, values + 2, 2);
          std::memcpy(&result.workedOutStamina, values + 4, 2);
        }
      } else if (!std::memcmp(type, "PRKR", 4)) {
        if (dataSize >= 5) {
          Data::Perk perk;
          std::memcpy(&perk.formId, data, 4);
          std::memcpy(&perk.rank, data + 4, 1);
          result.perks.push_back(perk);
        }
      } else if (!std::memcmp(type, "NAM6", 4) && dataSize >= 4) {
        std::memcpy(&result.height, data, 4);
      } else if (!std::memcmp(type, "INAM", 4)) {
        result.deathItem = (*reinterpret_cast<const uint32_t*>(data));
      }
    },
    compressedFieldsCache);

  result.objects = utils::GetContainerObjects(this, compressedFieldsCache);
  return result;
}

}
