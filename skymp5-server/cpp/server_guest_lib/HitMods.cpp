#include "HitMods.h"
#include "MpActor.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace HitMods {

const std::vector<std::string_view>& Names()
{
  static const std::vector<std::string_view> names = {
    kSneakAttackMult,         kDaggerSneakAttackMult, kHeavySetIncomingMult,
    kBlockStopsShots,         kAfterBlockMult,        kAfterBlockSeconds,
    kSwordCriticalChance,     kBluntArmourMult,       kBowArmourMult,
    kMountedMult,             kFullDrawMult,          kPowerSweepAngle,
    kDualWieldSpeedMult,      kPickpocketWornJewellery,
    kArmourSpellAdd
  };
  return names;
}

std::map<std::string, float> FromNames(
  const std::vector<std::pair<std::string, double>>& named)
{
  std::map<std::string, float> out;
  for (const auto& [name, value] : named) {
    const auto& names = Names();
    if (std::find(names.begin(), names.end(), std::string_view(name)) ==
          names.end() ||
        !std::isfinite(value) || value < 0) {
      throw std::runtime_error(
        "hitMods: not a name the engine has, or not a finite number of 0 or "
        "more: " +
        name);
    }
    out[name] = static_cast<float>(value);
  }
  return out;
}

float Of(const MpActor& actor, std::string_view name, float otherwise)
{
  const auto& mods = actor.GetGamemodeHitMods();
  const auto it = mods.find(std::string(name));
  return it == mods.end() ? otherwise : it->second;
}
}
