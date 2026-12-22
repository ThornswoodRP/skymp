#include "libespm/RACE.h"
#include "libespm/RecordHeaderAccess.h"
#include <cstring>
#include <string>

namespace espm {

RACE::Data RACE::GetData(
  CompressedFieldsCache& compressedFieldsCache) const noexcept
{
  Data result;
  // Thornswood #8986. NAM3 opens the behaviour graphs: its MNAM, then the
  // male graph's MODL, then FNAM and the female graph's MODL. MNAM, FNAM and
  // MODL come earlier too (the skeletons, the body parts), so only those
  // after NAM3 are read.
  enum class Graph
  {
    kNone,
    kOpened,
    kMale,
    kFemale
  } graph = Graph::kNone;
  RecordHeaderAccess::IterateFields(
    this,
    [&](const char* type, uint32_t size, const char* data) {
      if (!std::memcmp(type, "NAM3", 4)) {
        graph = Graph::kOpened;
      } else if (graph != Graph::kNone && !std::memcmp(type, "MNAM", 4)) {
        graph = Graph::kMale;
      } else if (graph != Graph::kNone && !std::memcmp(type, "FNAM", 4)) {
        graph = Graph::kFemale;
      } else if (graph != Graph::kNone && !std::memcmp(type, "MODL", 4)) {
        auto& path = graph == Graph::kMale ? result.maleBehaviorGraph
                                           : result.femaleBehaviorGraph;
        if (graph != Graph::kOpened && path.empty()) {
          path = std::string(data, strnlen(data, size));
        }
      } else if (graph != Graph::kNone && !std::memcmp(type, "NAM4", 4)) {
        graph = Graph::kNone;
      }
      if (!std::memcmp(type, "DATA", 4)) {
        for (size_t i = 0; i < result.skillBoosts.size(); ++i) {
          std::memcpy(&result.skillBoosts[i].actorValue, data + i * 2, 1);
          std::memcpy(&result.skillBoosts[i].boost, data + i * 2 + 1, 1);
        }
        std::memcpy(&result.maleHeight, data + 16, 4);
        std::memcpy(&result.femaleHeight, data + 20, 4);
        result.flags = *reinterpret_cast<const uint32_t*>(data + 32);
        result.startingHealth = *reinterpret_cast<const float*>(data + 36);
        result.startingMagicka = *reinterpret_cast<const float*>(data + 40);
        result.startingStamina = *reinterpret_cast<const float*>(data + 44);
        result.healRegen = *reinterpret_cast<const float*>(data + 84);
        result.magickaRegen = *reinterpret_cast<const float*>(data + 88);
        result.staminaRegen = *reinterpret_cast<const float*>(data + 92);
        result.unarmedDamage = *reinterpret_cast<const float*>(data + 96);
        result.unarmedReach = *reinterpret_cast<const float*>(data + 100);
      } else if (!std::memcmp(type, "SPLO", 4)) {
        result.spells.emplace(*reinterpret_cast<const uint32_t*>(data));
      } else if (!std::memcmp(type, "ATKR", 4) && size >= 4) {
        std::memcpy(&result.attackRace, data, 4);
      } else if (!std::memcmp(type, "WKMV", 4) && size >= 4) {
        std::memcpy(&result.walkMovementType, data, 4);
      } else if (!std::memcmp(type, "RNMV", 4) && size >= 4) {
        std::memcpy(&result.runMovementType, data, 4);
      } else if (!std::memcmp(type, "ATKD", 4) && size >= 16) {
        Data::Attack attack;
        std::memcpy(&attack.damageMult, data, 4);
        std::memcpy(&attack.flags, data + 12, 4);
        if (size >= 32) {
          std::memcpy(&attack.attackType, data + 28, 4);
        }
        result.attacks.push_back(attack);
      } else if (!std::memcmp(type, "ATKE", 4) && !result.attacks.empty() &&
                 result.attacks.back().event.empty()) {
        result.attacks.back().event = std::string(data, strnlen(data, size));
      }
    },
    compressedFieldsCache);
  return result;
}

}
