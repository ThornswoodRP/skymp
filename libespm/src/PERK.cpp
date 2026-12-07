#include "libespm/PERK.h"
#include "libespm/RecordHeaderAccess.h"
#include "libespm/Utils.h"
#include <cstring>

namespace espm {

namespace {
std::string ReadPerkZString(const char* data, uint32_t size)
{
  return std::string(data, strnlen(data, size));
}
}

PERK::Data PERK::GetData(
  CompressedFieldsCache& compressedFieldsCache) const noexcept
{
  Data result;
  // The effect being read: none before the first PRKE and after a PRKF, or
  // one of a type that is not an entry point.
  EntryPointEffect* effect = nullptr;
  bool inEffect = false;
  uint8_t effectType = 0;
  int tab = -1;
  std::vector<EntryPointEffect> read;

  RecordHeaderAccess::IterateFields(
    this,
    [&](const char* type, uint32_t dataSize, const char* data) {
      if (!std::memcmp(type, "PRKE", 4)) {
        inEffect = dataSize >= 3;
        effect = nullptr;
        tab = -1;
        if (!inEffect) {
          return;
        }
        effectType = static_cast<uint8_t>(data[0]);
        if (effectType == 2) {
          read.emplace_back();
          read.back().rank = static_cast<uint8_t>(data[1]);
          read.back().priority = static_cast<uint8_t>(data[2]);
        }
        return;
      }
      if (!inEffect || effectType != 2) {
        if (!std::memcmp(type, "PRKF", 4)) {
          inEffect = false;
        }
        return;
      }
      effect = &read.back();
      if (!std::memcmp(type, "DATA", 4)) {
        if (dataSize >= 3) {
          effect->entryPoint = static_cast<uint8_t>(data[0]);
          effect->function = static_cast<uint8_t>(data[1]);
          effect->tabs.resize(static_cast<uint8_t>(data[2]));
        }
      } else if (!std::memcmp(type, "PRKC", 4)) {
        tab = dataSize >= 1 ? static_cast<int8_t>(data[0]) : -1;
        if (tab >= 0 && static_cast<size_t>(tab) >= effect->tabs.size()) {
          effect->tabs.resize(static_cast<size_t>(tab) + 1);
        }
      } else if (!std::memcmp(type, "CTDA", 4)) {
        if (tab >= 0 && dataSize >= sizeof(CTDA)) {
          ConditionRecord condition;
          std::memcpy(&condition.ctda, data, sizeof(CTDA));
          effect->tabs[tab].push_back(std::move(condition));
        }
      } else if (!std::memcmp(type, "CIS1", 4)) {
        if (tab >= 0 && !effect->tabs[tab].empty()) {
          effect->tabs[tab].back().firstStringParameter =
            ReadPerkZString(data, dataSize);
        }
      } else if (!std::memcmp(type, "CIS2", 4)) {
        if (tab >= 0 && !effect->tabs[tab].empty()) {
          effect->tabs[tab].back().secondStringParameter =
            ReadPerkZString(data, dataSize);
        }
      } else if (!std::memcmp(type, "EPFT", 4)) {
        effect->dataType = dataSize >= 1 ? static_cast<uint8_t>(data[0]) : 0;
      } else if (!std::memcmp(type, "EPFD", 4)) {
        if (effect->dataType == 1 || effect->dataType == 2) {
          for (uint32_t at = 0; at + 4 <= dataSize; at += 4) {
            float value = 0.f;
            std::memcpy(&value, data + at, 4);
            effect->values.push_back(value);
          }
        }
      } else if (!std::memcmp(type, "PRKF", 4)) {
        inEffect = false;
        tab = -1;
      }
    },
    compressedFieldsCache);

  result.entryPoints = std::move(read);
  return result;
}

}
