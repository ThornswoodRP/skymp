#include "Destruction.h"
#include <algorithm>
#include <cmath>
#include <limits>

namespace Destruction {

namespace {
// Damage at 100 percent: any damage at all enters such a stage.
constexpr float kLeastDamage = 0.001f;

float RemainingPercent(const espm::DestructionData& data, float damage)
{
  if (data.health <= 0) {
    return damage > 0.f ? 0.f : 100.f;
  }
  const float health = static_cast<float>(data.health);
  return std::max(0.f, health - damage) / health * 100.f;
}
}

std::optional<Rules> RulesFor(const espm::Loader& loader, uint32_t baseId)
{
  auto base = loader.GetBrowser().LookupById(baseId);
  if (!base.rec) {
    return std::nullopt;
  }
  auto data =
    espm::GetDestructionData(base.rec, loader.GetBrowser().GetCache());
  if (!data.present || data.stages.empty()) {
    return std::nullopt;
  }
  return Rules{ std::move(data), base };
}

int StageFor(const espm::DestructionData& data, float damage)
{
  if (damage <= 0.f) {
    return 0;
  }
  const float remaining = RemainingPercent(data, damage);
  const espm::DestructionStage* deepest = nullptr;
  for (const auto& stage : data.stages) {
    if (remaining > static_cast<float>(stage.healthPercent)) {
      continue;
    }
    if (!deepest || stage.healthPercent < deepest->healthPercent ||
        (stage.healthPercent == deepest->healthPercent &&
         stage.index > deepest->index)) {
      deepest = &stage;
    }
  }
  return deepest ? deepest->index + 1 : 0;
}

const espm::DestructionStage* StageData(const espm::DestructionData& data,
                                        int stage)
{
  if (stage <= 0) {
    return nullptr;
  }
  for (const auto& entry : data.stages) {
    if (entry.index + 1 == stage) {
      return &entry;
    }
  }
  return nullptr;
}

bool TakesExternalDamage(const espm::DestructionData& data, int stage)
{
  for (int checked : { stage, stage + 1 }) {
    const auto* entry = StageData(data, checked);
    if (entry && (entry->flags & espm::DestructionStage::IgnoreExternalDamage)) {
      return false;
    }
  }
  return true;
}

float DamageToReach(const espm::DestructionData& data, int stage)
{
  const auto* entry = StageData(data, stage);
  if (!entry) {
    return 0.f;
  }
  const double health = static_cast<double>(std::max(data.health, 0));
  float damage = std::max(
    static_cast<float>(health -
                       health * static_cast<double>(entry->healthPercent) /
                         100.0),
    kLeastDamage);
  // The share is worked out in floats by StageFor: the least float that it
  // puts in the stage, not one a rounding leaves just short of it.
  for (int step = 0; step < 64 && StageFor(data, damage) < stage; ++step) {
    damage = std::nextafter(damage, std::numeric_limits<float>::infinity());
  }
  return damage;
}

}
