#pragma once

#include "Equipment.h"
#include "libespm/CombineBrowser.h"
#include "libespm/SPEL.h"
#include <algorithm>
#include <cstdint>
#include <string_view>
#include <vector>

namespace SpellcastingRobes {

// Skyrim assigns the same body clothing keywords to aprons and robes. Use
// winning record identities for robes, then give that list to the client.
inline bool IsRobe(std::string_view editorId, uint32_t bodySlots,
                   bool isClothing)
{
  if (!isClothing || !(bodySlots & (1u << 2))) {
    return false;
  }
  constexpr std::string_view robe = "robe";
  return std::search(editorId.begin(), editorId.end(), robe.begin(), robe.end(),
    [](char c, char lower) {
      return c == lower || c == lower - 'a' + 'A';
    }) != editorId.end();
}

inline bool IsHandSpell(const espm::SPEL::SPITData* item)
{
  using Spell = espm::SPEL;
  return item && item->type == Spell::SpellType::Spell &&
    (item->castType == Spell::CastType::FireAndForget ||
     item->castType == Spell::CastType::Concentration);
}

inline bool HasWornRobe(const Equipment& equipment,
                        const std::vector<uint32_t>& sortedRobes)
{
  const auto& entries = equipment.inv.entries;
  return std::any_of(entries.begin(), entries.end(), [&](const auto& entry) {
    return entry.count > 0 && entry.GetWorn() != Inventory::Worn::None &&
      std::binary_search(sortedRobes.begin(), sortedRobes.end(), entry.baseId);
  });
}

// What counts as a robe for one person: everybody's robes, and the clothes
// that are robes for them alone, a faction's own for its members
// (Thornswood #10547). No list at all when the server does not run Thornswood.
struct RobesFor
{
  const std::vector<uint32_t>* everybody = nullptr;
  const std::vector<uint32_t>* own = nullptr;

  explicit operator bool() const noexcept { return everybody != nullptr; }
};

inline bool HasWornRobe(const Equipment& equipment, const RobesFor& robes)
{
  return (robes.everybody && HasWornRobe(equipment, *robes.everybody)) ||
    (robes.own && HasWornRobe(equipment, *robes.own));
}

// A cast record has no requirement when the server does not run Thornswood.
inline bool CanCast(const espm::LookupResult& spell, const Equipment& equipment,
                    const RobesFor& robes, bool fromHand)
{
  if (!robes || !spell.rec ||
      spell.rec->GetType() != espm::SPEL::kType) {
    return true;
  }
  const auto* record = static_cast<const espm::SPEL*>(spell.rec);
  return !IsHandSpell(record->GetData(spell.parent->GetCache()).spellItem) ||
    (fromHand && HasWornRobe(equipment, robes));
}

}
