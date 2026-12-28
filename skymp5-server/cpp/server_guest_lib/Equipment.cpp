#include "Equipment.h"
#include "archives/JsonInputArchive.h"
#include "archives/JsonOutputArchive.h"
#include "archives/SimdJsonInputArchive.h"
#include <algorithm>
#include <fmt/format.h>
#include <optional>
#include <spdlog/spdlog.h>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

bool Equipment::IsSpellEquipped(const uint32_t spellFormId) const
{
  return spellFormId == leftSpell || spellFormId == rightSpell ||
    spellFormId == voiceSpell || spellFormId == instantSpell;
}

nlohmann::json Equipment::ToJson() const
{
  JsonOutputArchive ar;
  const_cast<Equipment*>(this)->Serialize(ar);
  return std::move(ar.j);
}

Equipment Equipment::FromJson(const simdjson::dom::element& element)
{
  SimdJsonInputArchive ar(element);
  Equipment res;
  res.Serialize(ar);
  return res;
}

Equipment Equipment::FromJson(const nlohmann::json& element)
{
  JsonInputArchive ar(element);
  Equipment res;
  res.Serialize(ar);
  return res;
}

std::string Equipment::WornList() const
{
  std::string res = "[";
  bool first = true;
  for (const auto& entry : inv.entries) {
    const auto worn = entry.GetWorn();
    if (worn == Inventory::Worn::None) {
      continue;
    }
    if (!first) {
      res += ",";
    }
    first = false;
    res += fmt::format("{:x}", entry.baseId);
    if (worn == Inventory::Worn::Left) {
      res += "L";
    }
  }
  res += "]";
  const std::pair<const char*, const std::optional<uint32_t>*> spells[] = {
    { "left", &leftSpell },
    { "right", &rightSpell },
    { "voice", &voiceSpell },
    { "instant", &instantSpell }
  };
  for (const auto& [hand, spell] : spells) {
    if (spell->value_or(0) != 0) {
      res += fmt::format(" {}={:x}", hand, spell->value());
    }
  }
  return res;
}

/*
  THORNSWOOD PATCH (Thornswood #4707). A WORN PIECE IS NAMED AS THE PACK
  NAMES IT.

  Thornswood keeps a piece's condition and its crude or masterwork make on
  the end of its name, "Iron Sword (Masterwork) (85%)", and only the server
  names a piece (durability, the benches and #4608's enchanted piece, all in
  Thornswood's gamemode). The damage formula reads both off the equipment
  record (TES5DamageFormula.cpp), and so do the gamemode's woven and lined
  marks. But that record was the game's own report, stored as it came: the
  pack had to hold the record, and the name was whatever the game said. The
  enchanting table lets anybody type a name, so a plain sword enchanted as
  "Steel Sword (Masterwork)" or "(120%)" was worn as one, and so was any
  name a changed client sent.

  So each entry of a report takes its name from a stack the pack holds of
  its record, with the same enchantment when the pack has one like that:
    1. the name the game reported, when the pack has a stack by it;
    2. otherwise the one name the pack's stacks of it carry;
    3. otherwise, when they carry several, the name the server's record has
       on the entry worn the same way, when that is still one of them. A
       report can cross a rename the server has just made, which renames the
       record in the same step (MpActor::RenameEquipment);
    4. otherwise the plain stack's (no name), and with no plain stack the
       pack's first, said in the log.
  A record the pack does not hold is left alone here: the inventory check
  in ActionListener::OnUpdateEquipment decides about it.
*/
namespace {
using PackStacksOfRecord = std::vector<const Inventory::Entry*>;

bool PackHasStackNamed(const PackStacksOfRecord& stacks,
                       const std::optional<std::string>& name)
{
  for (const auto* stack : stacks) {
    if (stack->name == name) {
      return true;
    }
  }
  return false;
}

std::optional<std::string> NameOfPackStack(const Inventory::Entry& reported,
                                           const PackStacksOfRecord& ofRecord,
                                           const Inventory& record)
{
  PackStacksOfRecord stacks;
  for (const auto* stack : ofRecord) {
    if (stack->enchantmentId == reported.enchantmentId) {
      stacks.push_back(stack);
    }
  }
  if (stacks.empty()) {
    stacks = ofRecord;
  }

  if (PackHasStackNamed(stacks, reported.name)) {
    return reported.name;
  }

  bool oneName = true;
  for (const auto* stack : stacks) {
    if (stack->name != stacks.front()->name) {
      oneName = false;
      break;
    }
  }
  if (oneName) {
    return stacks.front()->name;
  }

  std::optional<std::optional<std::string>> held;
  bool heldOne = true;
  for (const auto& entry : record.entries) {
    if (entry.baseId != reported.baseId ||
        entry.enchantmentId != reported.enchantmentId ||
        entry.GetWorn() != reported.GetWorn() ||
        !PackHasStackNamed(stacks, entry.name)) {
      continue;
    }
    if (held && *held != entry.name) {
      heldOne = false;
      break;
    }
    held = entry.name;
  }
  if (held && heldOne) {
    return *held;
  }

  const std::optional<std::string> chosen =
    PackHasStackNamed(stacks, std::nullopt) ? std::nullopt
                                            : stacks.front()->name;
  spdlog::warn("Equipment::TakeNamesFromPack - {:#x} was reported as \"{}\", "
               "which the pack has no stack by, and the pack has {} stacks "
               "of it by other names, so it is named \"{}\"",
               reported.baseId, reported.name.value_or(""), stacks.size(),
               chosen.value_or(""));
  return chosen;
}
}

bool Equipment::TakeNamesFromPack(const Inventory& pack,
                                  const Inventory& record)
{
  std::unordered_map<uint32_t, PackStacksOfRecord> stacks;
  for (const auto& entry : pack.entries) {
    if (entry.count > 0) {
      stacks[entry.baseId].push_back(&entry);
    }
  }

  bool changed = false;
  for (auto& entry : inv.entries) {
    auto it = stacks.find(entry.baseId);
    if (it == stacks.end()) {
      continue;
    }
    std::optional<std::string> name =
      NameOfPackStack(entry, it->second, record);
    if (name != entry.name) {
      entry.name = std::move(name);
      changed = true;
    }
  }
  return changed;
}

bool Equipment::TakeMagicFromPack(const Inventory& pack)
{
  bool leftOut = false;
  for (auto& entry : inv.entries) {
    const auto stackWith = [&](const auto& matches) {
      const auto it = std::find_if(pack.entries.begin(), pack.entries.end(),
                                   [&](const Inventory::Entry& stack) {
                                     return stack.count > 0 &&
                                       stack.baseId == entry.baseId &&
                                       matches(stack);
                                   });
      return it == pack.entries.end() ? nullptr : &*it;
    };
    if (entry.madeEnchantment) {
      const auto* stack = stackWith([&](const Inventory::Entry& stack) {
        return stack.madeEnchantment &&
          stack.enchantmentId == entry.enchantmentId;
      });
      if (stack) {
        entry.madeEnchantment = stack->madeEnchantment;
      } else {
        entry.madeEnchantment.reset();
        entry.enchantmentId.reset();
        leftOut = true;
      }
    }
    if (entry.poisonId || entry.madePoison) {
      const auto* stack = stackWith([&](const Inventory::Entry& stack) {
        return stack.poisonId && stack.poisonId == entry.poisonId &&
          stack.enchantmentId == entry.enchantmentId;
      });
      if (stack) {
        entry.poisonCount = stack->poisonCount;
        entry.madePoison = stack->madePoison;
      } else {
        entry.poisonId.reset();
        entry.poisonCount.reset();
        entry.madePoison.reset();
        leftOut = true;
      }
    }
  }
  return leftOut;
}

std::vector<Inventory::Worn> Equipment::TakeChargeFromPack(
  const Inventory& pack)
{
  std::vector<Inventory::Worn> res;
  for (auto& entry : inv.entries) {
    const Inventory::Entry* nearest = nullptr;
    for (const auto& stack : pack.entries) {
      if (stack.count > 0 && stack.baseId == entry.baseId &&
          stack.enchantmentId == entry.enchantmentId &&
          (!nearest ||
           stack.ChargeApart(entry) < nearest->ChargeApart(entry))) {
        nearest = &stack;
      }
    }
    if (!nearest) {
      continue;
    }
    if (nearest->ChargeApart(entry) > 0.f &&
        entry.GetWorn() != Inventory::Worn::None) {
      res.push_back(entry.GetWorn());
    }
    entry.chargePercent = nearest->chargePercent;
    entry.maxCharge = nearest->maxCharge;
  }
  return res;
}
