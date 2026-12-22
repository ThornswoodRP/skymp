#include "SoulTrap.h"

#include "MpActor.h"
#include "PerkEntryPoints.h"
#include "WorldState.h"
#include "libespm/espm.h"
#include <spdlog/spdlog.h>

namespace SoulTrap {

std::optional<Soul> SoulOf(const MpActor& victim)
{
  constexpr uint32_t kActorTypeNpc = 0x13794; // Skyrim.esm
  const auto worldState = victim.GetParent();
  if (!worldState || !worldState->HasEspm() || victim.IsCreatedAsPlayer()) {
    return std::nullopt;
  }
  if (PerkEntryPoints::HasKeyword(victim, kActorTypeNpc)) {
    return Soul{ 5, true };
  }
  const auto level = PerkEntryPoints::LevelOf(victim);
  if (!level) {
    spdlog::warn("SoulTrap {:x} - its record gives no level, so its soul has "
                 "no size",
                 victim.GetFormId());
    return std::nullopt;
  }
  uint8_t size = 1;
  // Skyrim.esm's own numbers, for a load order that sets none.
  for (const auto& [setting, usual] :
       { std::pair{ "iLesserSoulActorLevel", 4.f },
         std::pair{ "iCommonSoulActorLevel", 16.f },
         std::pair{ "iGreaterSoulActorLevel", 28.f },
         std::pair{ "iGrandSoulActorLevel", 38.f } }) {
    if (static_cast<float>(*level) >=
        worldState->GetGameSetting(setting, usual)) {
      ++size;
    }
  }
  return Soul{ size, false };
}

std::optional<Inventory::Entry> PickGem(WorldState& worldState,
                                        const Inventory& pack,
                                        const Soul& soul)
{
  std::optional<Inventory::Entry> best;
  std::pair<uint8_t, bool> bestRank;
  for (const auto& entry : pack.entries) {
    const auto lookup =
      worldState.GetEspm().GetBrowser().LookupById(entry.baseId);
    const auto gem = espm::Convert<espm::SLGM>(lookup.rec);
    if (!gem || entry.count == 0) {
      continue;
    }
    const auto data = gem->GetData(worldState.GetEspmCache());
    const bool holdsPeople =
      (gem->GetFlags() & espm::SLGM::kCanHoldNpcSoul) != 0;
    if (entry.soul.value_or(data.soul) != 0 || data.capacity < soul.size ||
        (soul.ofPeople && !holdsPeople)) {
      continue;
    }
    const std::pair rank{ data.capacity, holdsPeople };
    if (!best || rank < bestRank) {
      best = entry;
      bestRank = rank;
    }
  }
  if (best) {
    best->count = 1;
  }
  return best;
}

bool Trap(MpActor& trapper, MpActor& victim)
{
  const auto worldState = trapper.GetParent();
  if (!worldState || !victim.IsDead()) {
    return false;
  }
  const auto soul = SoulOf(victim);
  if (!soul) {
    return false;
  }
  const auto gem = PickGem(*worldState, trapper.GetInventory(), *soul);
  if (!gem) {
    spdlog::info("SoulTrap {:x} - {:x} has no empty gem for a soul of size "
                 "{}{}",
                 victim.GetFormId(), trapper.GetFormId(), soul->size,
                 soul->ofPeople ? " of a people" : "");
    return false;
  }
  if (!victim.TakeSoul()) {
    return false;
  }

  const auto lookup =
    worldState->GetEspm().GetBrowser().LookupById(gem->baseId);
  const auto data = espm::Convert<espm::SLGM>(lookup.rec)
                      ->GetData(worldState->GetEspmCache());
  Inventory::Entry filled = *gem;
  if (soul->size == data.capacity && data.filled) {
    // Full, a grand or a black gem becomes the game's own filled one. The
    // others' records name none, and stay themselves with the soul in them.
    filled.baseId = lookup.ToGlobalId(data.filled);
    filled.soul.reset();
  } else {
    filled.soul = soul->size;
  }
  trapper.RemoveItems({ *gem });
  trapper.AddItems({ filled });
  spdlog::info("SoulTrap {:x} - its soul of size {} went into {:x} of {:x}, "
               "now {:x}",
               victim.GetFormId(), soul->size, gem->baseId,
               trapper.GetFormId(), filled.baseId);
  return true;
}

}
