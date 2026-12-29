#include "Inventory.h"
#include "archives/JsonInputArchive.h"
#include "archives/JsonOutputArchive.h"
#include "archives/SimdJsonInputArchive.h"
#include <algorithm>
#include <fmt/format.h>
#include <limits>
#include <spdlog/spdlog.h>
#include <cmath>
#include <tuple>

Inventory::Entry::Entry()
{
}

Inventory::Entry::Entry(uint32_t baseId_, uint32_t count_,
                        const ExtraData& extraData_)
  : baseId(baseId_)
  , count(count_)
  , ExtraData(extraData_)
{
}

Inventory::Entry Inventory::Entry::FromJson(const simdjson::dom::element& e)
{
  std::string minifiedDump = simdjson::minify(e);
  nlohmann::json j = nlohmann::json::parse(minifiedDump);

  Entry res;
  JsonInputArchive ar(j);
  res.Serialize(ar);
  return res;
}

Inventory::Worn Inventory::Entry::GetWorn() const
{
  bool wornValue = worn_.value_or(false);
  bool wornLeftValue = wornLeft.value_or(false);

  if (wornLeftValue) {
    return Worn::Left;
  }
  if (wornValue) {
    return Worn::Right;
  }
  return Worn::None;
}

void Inventory::Entry::SetWorn(Inventory::Worn worn)
{
  if (worn == GetWorn()) {
    return;
  }

  switch (worn) {
    case Worn::None:
      worn_ = false;
      wornLeft = false;
      break;
    case Worn::Right:
      worn_ = true;
      wornLeft = false;
      break;
    case Worn::Left:
      worn_ = false;
      wornLeft = true;
      break;
    default:
      spdlog::warn("Inventory::SetWorn: unknown worn value {}",
                   static_cast<int>(worn));
      worn_ = false;
      wornLeft = false;
      break;
  }
}

namespace {
// Shared by a made bottle and a made enchantment (Thornswood #1649, #4513).
void RoundEffects(std::vector<Inventory::MadeEffect>& effects)
{
  for (auto& effect : effects) {
    if (!std::isfinite(effect.magnitude)) {
      effect.magnitude = 0.f;
    }
    effect.magnitude = std::round(effect.magnitude * 100.f) / 100.f;
  }
}

std::string CanonicalEffects(const std::vector<Inventory::MadeEffect>& effects)
{
  std::string text;
  for (const auto& effect : effects) {
    text += fmt::format("|{:x}:{:.2f}:{}:{}", effect.effectId,
                        effect.magnitude, effect.area, effect.duration);
  }
  return text;
}

// FNV-1a over the canonical text, in the made range.
uint32_t MadeId(const std::string& canonical)
{
  uint32_t hash = 2166136261u;
  for (unsigned char c : canonical) {
    hash ^= c;
    hash *= 16777619u;
  }
  return Inventory::kMadeIdFirst | (hash & (~Inventory::kMadeIdFirst));
}
}

float Inventory::Entry::ChargeApart(const Inventory::Entry& other) const
{
  // Above any weapon's charge: full is the furthest from empty.
  constexpr float kFull = 1000000.f;
  return std::abs(chargePercent.value_or(kFull) -
                  other.chargePercent.value_or(kFull));
}

bool Inventory::Entry::EqualExceptCount(const Inventory::Entry& other) const
{
  // GetWorn() instead of direct comparison because of possible false vs
  // nullopt mismatch. Logically it should be the same
  return std::make_tuple(baseId, health, enchantmentId, maxCharge,
                         removeEnchantmentOnUnequip, chargePercent, name, soul,
                         poisonId, poisonCount, GetWorn(), made,
                         madeEnchantment, npcEquipment.value_or(false),
                         reference, owner, madePoison) ==
    std::make_tuple(other.baseId, other.health, other.enchantmentId,
                    other.maxCharge, other.removeEnchantmentOnUnequip,
                    other.chargePercent, other.name, other.soul,
                    other.poisonId, other.poisonCount, other.GetWorn(),
                    other.made, other.madeEnchantment,
                    other.npcEquipment.value_or(false), other.reference,
                    other.owner, other.madePoison);
}

void Inventory::Round(Made& made)
{
  RoundEffects(made.effects);
}

void Inventory::Round(MadeEnchantment& enchantment)
{
  RoundEffects(enchantment.effects);
}

std::string Inventory::Canonical(const Made& made)
{
  // Two decimals, as Round leaves them; fmt prints a float's shortest
  // round-trip text, so "12.3" stays "12.3" on every machine.
  std::string text = made.poison ? "poison|" : "potion|";
  text += made.name;
  text += CanonicalEffects(made.effects);
  return text;
}

std::string Inventory::Canonical(const MadeEnchantment& enchantment)
{
  // A bottle's text starts "potion|" or "poison|", so no enchantment's text
  // is ever a bottle's. CanonicalEffects puts the "|" before each effect.
  std::string text =
    enchantment.weapon ? "weapon-enchantment" : "armour-enchantment";
  text += CanonicalEffects(enchantment.effects);
  return text;
}

uint32_t Inventory::MadeBaseId(const Made& made)
{
  return MadeId(Canonical(made));
}

uint32_t Inventory::MadeEnchantmentId(const MadeEnchantment& enchantment)
{
  return MadeId(Canonical(enchantment));
}

Inventory& Inventory::AddItem(uint32_t baseId, uint32_t count)
{
  return AddItems({ { baseId, count } });
}

namespace {
// Adds toAdd to entries, each entry joining the stack it matches. Returns
// the entry that would take its stack past what Entry::count holds, with
// entries left part done, or nullptr when everything was added.
const Inventory::Entry* AddEntries(std::vector<Inventory::Entry>& entries,
                                   const std::vector<Inventory::Entry>& toAdd)
{
  for (auto& entryToAdd : toAdd) {
    auto it = std::find_if(entries.begin(), entries.end(),
                           [&](const Inventory::Entry& entry) {
                             return entry.EqualExceptCount(entryToAdd);
                           });
    if (it == entries.end()) {
      entries.push_back(entryToAdd);
      continue;
    }
    if (entryToAdd.count > std::numeric_limits<uint32_t>::max() - it->count) {
      return &entryToAdd;
    }
    it->count += entryToAdd.count;
  }
  return nullptr;
}
}

Inventory& Inventory::AddItems(const std::vector<Entry>& toAdd)
{
  auto copy = entries;
  if (auto refused = AddEntries(copy, toAdd)) {
    throw std::runtime_error(fmt::format(
      "Inventory can't take {} more of {:#x}: one stack holds at most {}",
      refused->count, refused->baseId, std::numeric_limits<uint32_t>::max()));
  }
  entries = std::move(copy);
  return *this;
}

bool Inventory::CanAddItems(const std::vector<Entry>& toAdd) const
{
  auto copy = entries;
  return AddEntries(copy, toAdd) == nullptr;
}

Inventory& Inventory::RemoveItems(const std::vector<Entry>& entries)
{
  auto copy = *this;

  for (auto& e : entries) {
    if (!e.count)
      continue;

    uint32_t remaining = e.count;
    uint32_t totalRemoved = 0;
    for (auto& entry : copy.entries) {
      if (entry.EqualExceptCount(e)) {
        if (entry.count > remaining) {
          entry.count -= remaining;
          totalRemoved += remaining;
          remaining = 0;
          break;
        } else {
          totalRemoved += entry.count;
          remaining -= entry.count;
          entry.count = 0;
        }
      }
    }

    if (totalRemoved != e.count) {
      throw std::runtime_error(
        fmt::format("Source inventory doesn't have enough {:#x} ({} is "
                    "required while {} present)",
                    e.baseId, e.count, totalRemoved));
    }

    // remove empty entries
    copy.entries.erase(
      std::remove_if(copy.entries.begin(), copy.entries.end(),
                     [](const Entry& e) { return e.count == 0; }),
      copy.entries.end());
  }

  *this = copy;
  return *this;
}

std::vector<Inventory::Entry> Inventory::ResolveRemoval(
  const std::vector<Entry>& wanted) const
{
  auto left = entries;
  std::vector<Entry> taken;

  auto take = [&](const Entry& e, uint32_t& remaining, bool byName,
                  bool byReference = false, bool byOwner = false) {
    for (auto& entry : left) {
      if (!remaining) {
        return;
      }
      if (!entry.count) {
        continue;
      }
      // The first pass has emptied every exact match by the time the
      // second runs, so the second takes only the stacks with another name.
      Entry asWanted = entry;
      if (byName) {
        asWanted.name = e.name;
      }
      if (byReference) {
        asWanted.reference = e.reference;
      }
      if (byOwner) {
        asWanted.owner = e.owner;
      }
      if (!asWanted.EqualExceptCount(e)) {
        continue;
      }
      const uint32_t part = std::min(entry.count, remaining);
      Entry piece = entry;
      piece.count = part;
      auto it = std::find_if(taken.begin(), taken.end(), [&](const Entry& t) {
        return t.EqualExceptCount(piece);
      });
      if (it == taken.end()) {
        taken.push_back(piece);
      } else {
        it->count += part;
      }
      entry.count -= part;
      remaining -= part;
    }
  };

  for (auto& e : wanted) {
    if (!e.count) {
      continue;
    }
    uint32_t remaining = e.count;
    take(e, remaining, false);
    if (!e.name) {
      // Thornswood #4608: a wanted entry with a name takes its own stack.
      take(e, remaining, true);
    }
    if (!e.reference) {
      // Thornswood #8404: then an item with its own reference.
      take(e, remaining, false, true);
      if (!e.name) {
        take(e, remaining, true, true);
      }
    }
    if (!e.owner) {
      // Thornswood #9080: then the holder's stolen goods. An apple taken
      // from a shop is still eaten, and stolen iron still smelted.
      for (int pass = 0; pass < 4 && remaining; ++pass) {
        const bool byName = pass & 1, byReference = pass & 2;
        if ((byName && e.name) || (byReference && e.reference)) {
          continue;
        }
        take(e, remaining, byName, byReference, true);
      }
    }
    if (remaining) {
      throw std::runtime_error(
        fmt::format("Source inventory doesn't have enough {:#x} ({} is "
                    "required while {} present)",
                    e.baseId, e.count, e.count - remaining));
    }
  }
  return taken;
}

Inventory::Entry Inventory::MatchClientStack(const Entry& asked) const
{
  for (const auto& entry : entries) {
    if (entry.EqualExceptCount(asked)) {
      return asked;
    }
  }
  // Holding enough first, then marked as asked, then the nearest charge.
  const Entry* meant = nullptr;
  const auto rank = [&](const Entry& entry) {
    return std::make_tuple(entry.count < asked.count,
                           entry.owner.has_value() != asked.owner.has_value(),
                           entry.ChargeApart(asked));
  };
  for (const auto& entry : entries) {
    Entry asWanted = entry;
    asWanted.owner = asked.owner;
    asWanted.chargePercent = asked.chargePercent;
    if (asWanted.EqualExceptCount(asked) &&
        (!meant || rank(entry) < rank(*meant))) {
      meant = &entry;
    }
  }
  Entry res = asked;
  if (meant) {
    res.owner = meant->owner;
    res.chargePercent = meant->chargePercent;
  }
  return res;
}

std::optional<Inventory::Entry> Inventory::ResolveDrop(
  uint32_t baseId, uint32_t count,
  const std::optional<std::string>& name) const
{
  if (!count || (name && name->empty())) {
    return std::nullopt;
  }

  // The name selects a stack. All extras, including ownership, come from
  // the pack. Two entries differing only in a server reference are one
  // visible stack. A different book number on the same title is not.
  const Entry plain(baseId, count);
  std::optional<Entry> selected;
  uint64_t available = 0, plainCount = 0;
  bool ambiguous = false;
  for (const auto& held : entries) {
    if (held.baseId != baseId || !held.count || (name && held.name != name)) {
      continue;
    }
    auto piece = held;
    piece.reference.reset();
    if (!name && piece.EqualExceptCount(plain)) {
      // Preserve plain-first for the old base-and-count message (#1719).
      plainCount += piece.count;
      if (plainCount >= count) {
        return plain;
      }
    }
    if (!selected) {
      selected = piece;
    } else if (!piece.EqualExceptCount(*selected)) {
      ambiguous = true;
    }
    available += piece.count;
  }
  if (!name && available < count) {
    // Preserve the engine's normal overdraw error for the old message.
    throw std::runtime_error(
      fmt::format("Source inventory doesn't have enough {:#x} ({} is "
                  "required while {} present)",
                  baseId, count, available));
  }
  if (ambiguous || !selected || available < count) {
    return std::nullopt;
  }
  selected->count = count;
  return selected;
}

std::vector<Inventory::Entry> Inventory::ResolveReferences(
  const std::vector<Entry>& wanted) const
{
  auto left = entries;
  std::vector<Entry> taken;
  for (auto& e : wanted) {
    if (!e.count) {
      continue;
    }
    uint32_t remaining = e.count;
    // Exact stacks first, then (for an entry naming no reference) the items
    // that differ from it only in their reference.
    for (int pass = 0; pass < (e.reference ? 1 : 2) && remaining; ++pass) {
      for (auto& entry : left) {
        if (!remaining) {
          break;
        }
        if (!entry.count) {
          continue;
        }
        Entry asWanted = entry;
        if (pass == 1) {
          asWanted.reference = e.reference;
        }
        if (!asWanted.EqualExceptCount(e)) {
          continue;
        }
        const uint32_t part = std::min(entry.count, remaining);
        Entry piece = entry;
        piece.count = part;
        // Pieces of one kind join into one taken entry only while the sum
        // fits a count; two full stacks stay two entries.
        auto it =
          std::find_if(taken.begin(), taken.end(), [&](const Entry& t) {
            return t.EqualExceptCount(piece) &&
              t.count <= std::numeric_limits<uint32_t>::max() - part;
          });
        if (it == taken.end()) {
          taken.push_back(piece);
        } else {
          it->count += part;
        }
        entry.count -= part;
        remaining -= part;
      }
    }
    if (remaining) {
      throw std::runtime_error(
        fmt::format("Source inventory doesn't have enough {:#x} ({} is "
                    "required while {} present)",
                    e.baseId, e.count, e.count - remaining));
    }
  }
  return taken;
}

std::vector<Inventory::Entry> Inventory::StacksForScriptRemoval(
  uint32_t baseId, uint64_t count, bool keepNpcEquipment) const
{
  const Entry plain(baseId, 0);
  auto pass = [&](const Entry& entry) {
    if (entry.EqualExceptCount(plain)) {
      return 0;
    }
    return entry.GetWorn() == Worn::None ? 1 : 2;
  };

  std::vector<Entry> taken;
  for (int now = 0; now < 3 && count; ++now) {
    for (const auto& held : entries) {
      if (!count) {
        break;
      }
      if (held.baseId != baseId || !held.count || pass(held) != now) {
        continue;
      }
      if (keepNpcEquipment && held.npcEquipment.value_or(false)) {
        continue;
      }
      Entry piece = held;
      piece.count =
        static_cast<uint32_t>(std::min<uint64_t>(count, held.count));
      taken.push_back(piece);
      count -= piece.count;
    }
  }
  return taken;
}

Inventory Inventory::WithoutReferences() const
{
  // An item with its own reference is shown in the stack of its kind, as the
  // game shows it, so a pack reads the same whichever of its items has one.
  Inventory res;
  for (auto entry : entries) {
    if (!entry.count) {
      continue;
    }
    entry.reference.reset();
    auto it = std::find_if(
      res.entries.begin(), res.entries.end(), [&](const Entry& shown) {
        return shown.EqualExceptCount(entry) &&
          shown.count <= std::numeric_limits<uint32_t>::max() - entry.count;
      });
    if (it == res.entries.end()) {
      res.entries.push_back(entry);
    } else {
      it->count += entry.count;
    }
  }
  return res;
}

std::vector<uint32_t> Inventory::References() const
{
  std::vector<uint32_t> res;
  for (auto& entry : entries) {
    if (entry.reference && entry.count) {
      res.push_back(*entry.reference);
    }
  }
  return res;
}

Inventory Inventory::KeepReferences(const Inventory& before,
                                   const Inventory& written)
{
  Inventory res = written;
  const auto present = res.References();
  for (auto& held : before.entries) {
    if (!held.reference || !held.count ||
        std::find(present.begin(), present.end(), *held.reference) !=
          present.end()) {
      continue;
    }
    Entry plain = held;
    plain.reference.reset();
    // The same item first, then the same item under another name (the
    // gamemode renames a piece, Thornswood #4707).
    bool kept = false;
    for (int byName = 0; byName < 2 && !kept; ++byName) {
      for (size_t i = 0; i < res.entries.size(); ++i) {
        auto& entry = res.entries[i];
        if (entry.reference || !entry.count) {
          continue;
        }
        Entry asWritten = plain;
        if (byName) {
          asWritten.name = entry.name;
        }
        if (!entry.EqualExceptCount(asWritten)) {
          continue;
        }
        Entry item = entry;
        item.count = 1;
        item.reference = held.reference;
        if (--entry.count == 0) {
          res.entries.erase(res.entries.begin() + i);
        }
        res.entries.push_back(item);
        kept = true;
        break;
      }
    }
  }
  return res;
}

Inventory Inventory::ReferencesGone(const Inventory& before,
                                   const Inventory& after)
{
  const auto kept = after.References();
  Inventory res;
  for (auto& entry : before.entries) {
    if (entry.reference && entry.count &&
        std::find(kept.begin(), kept.end(), *entry.reference) == kept.end()) {
      res.entries.push_back(entry);
    }
  }
  return res;
}

bool Inventory::HasItem(uint32_t baseId) const
{
  for (auto& entry : entries) {
    if (entry.baseId == baseId) {
      return true;
    }
  }
  return false;
}

uint64_t Inventory::GetItemCount(uint32_t baseId) const
{
  uint64_t sum = 0;
  for (auto& entry : entries) {
    if (entry.baseId == baseId) {
      sum += entry.count;
    }
  }
  return sum;
}

uint64_t Inventory::GetTotalItemCount() const
{
  uint64_t sum = 0;
  for (auto& entry : entries) {
    sum += entry.count;
  }
  return sum;
}

bool Inventory::IsEmpty() const
{
  return entries.empty();
}

nlohmann::json Inventory::ToJson() const
{
  JsonOutputArchive ar;
  const_cast<Inventory*>(this)->Serialize(ar);
  return std::move(ar.j);
}

nlohmann::json Inventory::EntryToGamemodeJson(const Entry& entry)
{
  Inventory one;
  one.entries.push_back(entry);
  one.entries.front().reference.reset();
  return std::move(one.ToJson()["entries"][0]);
}

Inventory Inventory::FromJson(const simdjson::dom::element& element)
{
  SimdJsonInputArchive ar(element);
  Inventory res;
  res.Serialize(ar);
  return res;
}

Inventory Inventory::FromJson(const nlohmann::json& j)
{
  // The archive names the key and the value it refused; this says it was an
  // inventory that could not be read (Thornswood #5819).
  try {
    JsonInputArchive ar(j);
    Inventory res;
    res.Serialize(ar);
    return res;
  } catch (const std::exception& e) {
    throw std::runtime_error(
      fmt::format("Inventory can't be read: {}", e.what()));
  }
}

Inventory Inventory::FromGamemodeJson(const nlohmann::json& j)
{
  auto res = FromJson(j);
  for (const auto& entry : res.entries) {
    if (entry.baseId == 0 || entry.count == 0) {
      throw std::runtime_error(fmt::format(
        "Inventory entry {:#x} x {}: an entry must name an item and hold "
        "from 1 to {} of it",
        entry.baseId, entry.count, std::numeric_limits<uint32_t>::max()));
    }
    if (entry.reference) {
      // Thornswood #8404: the gamemode is never shown one, see
      // KeepReferences.
      throw std::runtime_error(fmt::format(
        "Inventory entry {:#x} names reference {:#x}: an item's reference is "
        "the server's own",
        entry.baseId, *entry.reference));
    }
  }
  return res;
}
