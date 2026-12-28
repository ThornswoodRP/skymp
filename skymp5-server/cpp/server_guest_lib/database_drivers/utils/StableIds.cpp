#include "StableIds.h"
#include "FormDesc.h"
#include "Inventory.h"
#include "archives/JsonInputArchive.h"
#include <fmt/format.h>
#include <stdexcept>
#include <utility>

namespace {
constexpr uint32_t kCreatedFirst = 0xFF000000;

template <class T>
T FromJson(const nlohmann::json& j)
{
  T res;
  JsonInputArchive ar(j);
  res.Serialize(ar);
  return res;
}

bool Has(const nlohmann::json& object, const char* key)
{
  auto it = object.find(key);
  return it != object.end() && !it->is_null();
}

std::optional<uint32_t> Number(const nlohmann::json& value)
{
  if (value.is_number_unsigned()) {
    auto v = value.get<uint64_t>();
    if (v <= 0xFFFFFFFFull) {
      return static_cast<uint32_t>(v);
    }
  } else if (value.is_number_integer()) {
    auto v = value.get<int64_t>();
    if (v >= 0 && v <= 0xFFFFFFFFll) {
      return static_cast<uint32_t>(v);
    }
  }
  return std::nullopt;
}
}

StableIds::StableIds(espm::LoadOrder loadOrder_,
                     std::vector<std::string> forgetPlugins_,
                     std::optional<Place> startPoint_)
  : loadOrder(std::move(loadOrder_))
  , forgetPlugins(forgetPlugins_.begin(), forgetPlugins_.end())
  , startPoint(std::move(startPoint_))
{
  for (const auto& name : forgetPlugins) {
    if (loadOrder.FindByFileName(name)) {
      throw std::runtime_error(
        fmt::format("forgetPlugins names {}, which the server loads; a plugin "
                    "that is loaded keeps everything that came from it",
                    name));
    }
  }
}

nlohmann::json StableIds::EncodeId(uint32_t id, const std::string& where,
                                   Notes& notes) const
{
  if (id == 0 || id >= kCreatedFirst) {
    return id;
  }
  auto position = loadOrder.FindByFormId(id);
  if (!position) {
    notes.push_back(fmt::format(
      "{} is {:x}, which no loaded plugin owns; kept as that number", where,
      id));
    return id;
  }
  const auto slot = loadOrder.GetSlot(*position);
  return FormDesc(id & slot.LocalIdMask(), loadOrder[*position]).ToString();
}

std::optional<uint32_t> StableIds::DecodeId(const nlohmann::json& value,
                                            const std::string& where,
                                            RawIds raw, Notes& notes) const
{
  if (auto number = Number(value)) {
    if (raw == RawIds::Refuse && *number != 0 && *number < kCreatedFirst) {
      if (auto position = loadOrder.FindByFormId(*number)) {
        throw std::runtime_error(fmt::format(
          "{} is the raw id {:x}, which {} owns. A form saved since the "
          "wipe keeps a plugin's id as id:Plugin, so this one was written "
          "before it. Nothing was changed",
          where, *number, loadOrder[*position]));
      }
    }
    return number;
  }
  if (!value.is_string()) {
    throw std::runtime_error(
      fmt::format("{} is {}, which is neither an id nor a plugin's form",
                  where, value.dump()));
  }
  const auto text = value.get<std::string>();
  const auto desc = FormDesc::FromString(text);
  if (desc.file.empty() || desc.ToString() != text) {
    throw std::runtime_error(
      fmt::format("{} is \"{}\", which names no plugin's form", where, text));
  }
  const auto position = loadOrder.FindByFileName(desc.file);
  if (!position) {
    if (forgetPlugins.count(desc.file)) {
      notes.push_back(
        fmt::format("{} was {}; {} is in forgetPlugins, so it was dropped",
                    where, text, desc.file));
      return std::nullopt;
    }
    throw std::runtime_error(fmt::format(
      "{} is {}, but {} is not in the server's load order. Nothing was "
      "changed. Load the plugin again, or name it in forgetPlugins to drop "
      "everything that came from it",
      where, text, desc.file));
  }
  const auto slot = loadOrder.GetSlot(*position);
  if ((desc.shortFormId & ~slot.LocalIdMask()) != 0) {
    throw std::runtime_error(
      fmt::format("{} is {}, which names no form: {} is a {} plugin", where,
                  text, desc.file, slot.light ? "light" : "full"));
  }
  return slot.ToId(desc.shortFormId);
}

void StableIds::EncodeExtra(nlohmann::json& extra, bool hasBaseId,
                            const std::string& where, Notes& notes) const
{
  // Whether the made ids are the hashes of what the entry carries is asked
  // before the effects inside are rewritten.
  bool madeBase = false;
  if (hasBaseId && Has(extra, "made")) {
    auto baseId = Number(extra.at("baseId"));
    madeBase = baseId &&
      *baseId ==
        Inventory::MadeBaseId(FromJson<Inventory::Made>(extra["made"]));
  }
  bool madeEnchantment = false;
  if (Has(extra, "madeEnchantment") && Has(extra, "enchantmentId")) {
    auto enchantmentId = Number(extra.at("enchantmentId"));
    madeEnchantment = enchantmentId &&
      *enchantmentId ==
        Inventory::MadeEnchantmentId(FromJson<Inventory::MadeEnchantment>(
          extra["madeEnchantment"]));
  }
  // Thornswood #10529: the poison on a blade, as the bottle it came in.
  bool madePoison = false;
  if (Has(extra, "madePoison") && Has(extra, "poisonId")) {
    auto poisonId = Number(extra.at("poisonId"));
    madePoison = poisonId &&
      *poisonId ==
        Inventory::MadeBaseId(FromJson<Inventory::Made>(extra["madePoison"]));
  }

  for (const char* key : { "made", "madeEnchantment", "madePoison" }) {
    if (!Has(extra, key)) {
      continue;
    }
    auto& effects = extra[key]["effects"];
    for (size_t i = 0; i < effects.size(); ++i) {
      auto& effectId = effects[i]["effectId"];
      if (auto id = Number(effectId)) {
        effectId =
          EncodeId(*id, fmt::format("{} {} effect {}", where, key, i), notes);
      }
    }
  }

  if (hasBaseId) {
    auto& baseId = extra["baseId"];
    if (madeBase) {
      baseId = kMade;
    } else if (auto id = Number(baseId)) {
      baseId = EncodeId(*id, where + " baseId", notes);
    }
  }
  if (Has(extra, "enchantmentId")) {
    auto& enchantmentId = extra["enchantmentId"];
    if (madeEnchantment) {
      enchantmentId = kMade;
    } else if (auto id = Number(enchantmentId)) {
      enchantmentId = EncodeId(*id, where + " enchantmentId", notes);
    }
  }
  if (Has(extra, "poisonId")) {
    auto& poisonId = extra["poisonId"];
    if (madePoison) {
      poisonId = kMade;
    } else if (auto id = Number(poisonId)) {
      poisonId = EncodeId(*id, where + " poisonId", notes);
    }
  }
  // Thornswood #9080: an NPC or a faction of the load order, or a
  // character, whose ids are the server's own and kept as they are.
  if (Has(extra, "owner")) {
    auto& owner = extra["owner"];
    if (auto id = Number(owner)) {
      owner = EncodeId(*id, where + " owner", notes);
    }
  }
}

bool StableIds::DecodeExtra(nlohmann::json& extra, bool hasBaseId,
                            const std::string& where, RawIds raw,
                            Notes& notes) const
{
  // Effects first: the made ids are hashes over them.
  bool keepMade = true;
  bool keepMadeEnchantment = true;
  bool keepMadePoison = true;
  for (const auto& [key, kept] : { std::pair{ "made", &keepMade },
                                   { "madeEnchantment", &keepMadeEnchantment },
                                   { "madePoison", &keepMadePoison } }) {
    if (!Has(extra, key)) {
      continue;
    }
    auto& effects = extra[key]["effects"];
    bool keep = true;
    for (size_t i = 0; i < effects.size(); ++i) {
      auto& effectId = effects[i]["effectId"];
      auto id = DecodeId(
        effectId, fmt::format("{} {} effect {}", where, key, i), raw, notes);
      if (id) {
        effectId = *id;
      } else {
        keep = false;
      }
    }
    *kept = keep;
  }

  if (!keepMade) {
    // A bottle is what is in it; one of its effects is gone, so it is.
    if (hasBaseId) {
      notes.push_back(where +
                      " was a made bottle with an effect from a "
                      "forgotten plugin, so it was dropped");
      return false;
    }
    extra.erase("made");
  }
  if (!keepMadeEnchantment) {
    // The piece stays; the enchantment made on it goes.
    notes.push_back(where +
                    " lost its made enchantment, which had an "
                    "effect from a forgotten plugin");
    extra.erase("madeEnchantment");
    extra.erase("enchantmentId");
  }
  if (!keepMadePoison) {
    // The weapon stays, clean.
    notes.push_back(where +
                    " lost the poison on it, which had an effect from a "
                    "forgotten plugin");
    for (const char* key : { "madePoison", "poisonId", "poisonCount" }) {
      extra.erase(key);
    }
  }

  if (hasBaseId) {
    auto& baseId = extra.at("baseId");
    if (baseId == kMade) {
      if (!Has(extra, "made")) {
        throw std::runtime_error(where +
                                 " has a made baseId but carries no made");
      }
      baseId =
        Inventory::MadeBaseId(FromJson<Inventory::Made>(extra.at("made")));
    } else if (auto id = DecodeId(baseId, where + " baseId", raw, notes)) {
      baseId = *id;
    } else {
      return false;
    }
  }

  if (Has(extra, "enchantmentId")) {
    auto& enchantmentId = extra.at("enchantmentId");
    if (enchantmentId == kMade) {
      if (!Has(extra, "madeEnchantment")) {
        throw std::runtime_error(
          where + " has a made enchantmentId but carries no madeEnchantment");
      }
      enchantmentId = Inventory::MadeEnchantmentId(
        FromJson<Inventory::MadeEnchantment>(extra.at("madeEnchantment")));
    } else if (auto id = DecodeId(enchantmentId, where + " enchantmentId", raw,
                                  notes)) {
      enchantmentId = *id;
    } else {
      extra.erase("enchantmentId");
    }
  }

  if (Has(extra, "poisonId")) {
    if (extra.at("poisonId") == kMade) {
      if (!Has(extra, "madePoison")) {
        throw std::runtime_error(
          where + " has a made poisonId but carries no madePoison");
      }
      extra["poisonId"] =
        Inventory::MadeBaseId(FromJson<Inventory::Made>(extra["madePoison"]));
    } else if (auto id = DecodeId(extra.at("poisonId"), where + " poisonId",
                                  raw, notes)) {
      extra["poisonId"] = *id;
    } else {
      extra.erase("poisonId");
      extra.erase("poisonCount");
    }
  }
  if (Has(extra, "owner")) {
    // An owner from a forgotten plugin is gone, and the item is nobody's.
    if (auto id = DecodeId(extra.at("owner"), where + " owner", raw, notes)) {
      extra["owner"] = *id;
    } else {
      extra.erase("owner");
    }
  }
  return true;
}

void StableIds::EncodeInventory(nlohmann::json& inventory,
                                const std::string& where, Notes& notes) const
{
  if (!inventory.is_object() || !Has(inventory, "entries")) {
    return;
  }
  auto& entries = inventory["entries"];
  for (size_t i = 0; i < entries.size(); ++i) {
    EncodeExtra(entries[i], true, fmt::format("{} entry {}", where, i), notes);
  }
}

void StableIds::DecodeInventory(nlohmann::json& inventory,
                                const std::string& where, Notes& notes) const
{
  DecodeEntries(inventory, where, RawIds::Read, notes);
}

void StableIds::DecodeEntries(nlohmann::json& inventory,
                              const std::string& where, RawIds raw,
                              Notes& notes) const
{
  if (!inventory.is_object() || !Has(inventory, "entries")) {
    return;
  }
  auto& entries = inventory["entries"];
  auto kept = nlohmann::json::array();
  for (size_t i = 0; i < entries.size(); ++i) {
    if (DecodeExtra(entries[i], true, fmt::format("{} entry {}", where, i),
                    raw, notes)) {
      kept.push_back(std::move(entries[i]));
    }
  }
  entries = std::move(kept);
}

namespace {
const char* const kSpellSlots[] = { "leftSpell", "rightSpell", "voiceSpell",
                                    "instantSpell" };
}

void StableIds::Encode(nlohmann::json& changeForm, Notes& notes) const
{
  const std::string form =
    "form " + changeForm.value("formDesc", std::string("?"));

  if (Has(changeForm, "inv")) {
    EncodeInventory(changeForm["inv"], form + " inv", notes);
  }

  if (Has(changeForm, "equipmentDump")) {
    auto& equipment = changeForm["equipmentDump"];
    if (Has(equipment, "inv")) {
      EncodeInventory(equipment["inv"], form + " equipment", notes);
    }
    for (const char* slot : kSpellSlots) {
      if (Has(equipment, slot)) {
        if (auto id = Number(equipment[slot])) {
          equipment[slot] = EncodeId(*id, form + " " + slot, notes);
        }
      }
    }
  }

  if (Has(changeForm, "learnedSpells")) {
    auto& spells = changeForm["learnedSpells"];
    for (auto& spell : spells) {
      if (auto id = Number(spell)) {
        spell = EncodeId(*id, form + " learned spell", notes);
      }
    }
  }

  if (Has(changeForm, "learnedEnchantments")) {
    for (auto& effect : changeForm["learnedEnchantments"]) {
      if (auto id = Number(effect)) {
        effect = EncodeId(*id, form + " learned enchantment", notes);
      }
    }
  }

  if (Has(changeForm, "appearanceDump")) {
    auto& appearance = changeForm["appearanceDump"];
    for (const char* key : { "raceId", "headTextureSetId" }) {
      if (Has(appearance, key)) {
        if (auto id = Number(appearance[key])) {
          appearance[key] = EncodeId(*id, form + " " + key, notes);
        }
      }
    }
    if (Has(appearance, "headpartIds")) {
      for (auto& part : appearance["headpartIds"]) {
        if (auto id = Number(part)) {
          part = EncodeId(*id, form + " head part", notes);
        }
      }
    }
  }

  if (Has(changeForm, "effects")) {
    for (auto& effect : changeForm["effects"]) {
      if (Has(effect, "effectId")) {
        if (auto id = Number(effect["effectId"])) {
          effect["effectId"] = EncodeId(*id, form + " active effect", notes);
        }
      }
    }
  }

  if (Has(changeForm, "pickupExtra")) {
    EncodeExtra(changeForm["pickupExtra"], false, form + " pickupExtra",
                notes);
  }

  // Thornswood #9080: who the gamemode said owns this reference.
  if (Has(changeForm, "owner")) {
    if (auto id = Number(changeForm["owner"])) {
      changeForm["owner"] = EncodeId(*id, form + " owner", notes);
    }
  }
}

std::optional<std::string> StableIds::Forgotten(
  const nlohmann::json& changeForm, const char* key) const
{
  if (!Has(changeForm, key) || !changeForm[key].is_string()) {
    return std::nullopt;
  }
  const auto desc = FormDesc::FromString(changeForm[key].get<std::string>());
  if (desc.file.empty() || loadOrder.FindByFileName(desc.file) ||
      !forgetPlugins.count(desc.file)) {
    // Loaded, made by the server, or a plugin nobody forgot: the world's
    // own reading of it says what is wrong with the last.
    return std::nullopt;
  }
  return desc.file;
}

StableIds::Form StableIds::DecodePlace(nlohmann::json& changeForm,
                                       const std::string& form,
                                       Notes& notes) const
{
  for (const char* key : { "formDesc", "baseDesc" }) {
    if (auto plugin = Forgotten(changeForm, key)) {
      notes.push_back(fmt::format(
        "{} was dropped with all it held: its {} is {}, and {} is in "
        "forgetPlugins",
        form, key, changeForm[key].get<std::string>(), *plugin));
      return Form::Drop;
    }
  }
  if (Has(changeForm, "templateChain")) {
    for (auto& entry : changeForm["templateChain"]) {
      if (!entry.is_string()) {
        continue;
      }
      const auto desc = FormDesc::FromString(entry.get<std::string>());
      if (!desc.file.empty() && !loadOrder.FindByFileName(desc.file) &&
          forgetPlugins.count(desc.file)) {
        notes.push_back(fmt::format(
          "{} was dropped with all it held: its template {} is {}'s, which "
          "is in forgetPlugins",
          form, entry.get<std::string>(), desc.file));
        return Form::Drop;
      }
    }
  }

  const bool person = changeForm.value("profileId", -1) >= 0;
  const auto cell = Forgotten(changeForm, "worldOrCellDesc");
  const auto spawn = Forgotten(changeForm, "spawnPoint_cellOrWorldDesc");

  if (!person) {
    if (cell) {
      notes.push_back(fmt::format(
        "{} was dropped with all it held: it stood in {}, and {} is in "
        "forgetPlugins",
        form, changeForm["worldOrCellDesc"].get<std::string>(), *cell));
      return Form::Drop;
    }
    if (spawn) {
      notes.push_back(fmt::format(
        "{} respawned in {}, and {} is in forgetPlugins; it respawns where "
        "it stands now",
        form, changeForm["spawnPoint_cellOrWorldDesc"].get<std::string>(),
        *spawn));
      changeForm["spawnPoint_cellOrWorldDesc"] = changeForm["worldOrCellDesc"];
      if (Has(changeForm, "position")) {
        changeForm["spawnPoint_pos"] = changeForm["position"];
      }
      if (Has(changeForm, "angle")) {
        changeForm["spawnPoint_rot"] = changeForm["angle"];
      }
    }
    return Form::Keep;
  }

  if (spawn) {
    if (!startPoint) {
      throw std::runtime_error(fmt::format(
        "{} is a character who respawns in {}, and {} is in forgetPlugins, "
        "but the settings name no startPoints to put them at. Nothing was "
        "changed",
        form, changeForm["spawnPoint_cellOrWorldDesc"].get<std::string>(),
        *spawn));
    }
    notes.push_back(fmt::format(
      "{} respawned in {}, and {} is in forgetPlugins; they respawn at the "
      "server's start point in {} now",
      form, changeForm["spawnPoint_cellOrWorldDesc"].get<std::string>(),
      *spawn, startPoint->cellOrWorld));
    changeForm["spawnPoint_cellOrWorldDesc"] = startPoint->cellOrWorld;
    changeForm["spawnPoint_pos"] = { startPoint->pos[0], startPoint->pos[1],
                                     startPoint->pos[2] };
    changeForm["spawnPoint_rot"] = { 0.f, 0.f, startPoint->angleZ };
  }
  if (cell) {
    notes.push_back(fmt::format(
      "{} is a character who stood in {}, and {} is in forgetPlugins; they "
      "are at their spawn point in {} now",
      form, changeForm["worldOrCellDesc"].get<std::string>(), *cell,
      changeForm.value("spawnPoint_cellOrWorldDesc", std::string("?"))));
    changeForm["worldOrCellDesc"] = changeForm["spawnPoint_cellOrWorldDesc"];
    if (Has(changeForm, "spawnPoint_pos")) {
      changeForm["position"] = changeForm["spawnPoint_pos"];
    }
    if (Has(changeForm, "spawnPoint_rot")) {
      changeForm["angle"] = changeForm["spawnPoint_rot"];
    }
  }
  return Form::Keep;
}

StableIds::Form StableIds::Decode(nlohmann::json& changeForm,
                                  Notes& notes) const
{
  const std::string form =
    "form " + changeForm.value("formDesc", std::string("?"));

  if (DecodePlace(changeForm, form, notes) == Form::Drop) {
    return Form::Drop;
  }

  if (Has(changeForm, "inv")) {
    DecodeEntries(changeForm["inv"], form + " inv", RawIds::Refuse, notes);
  }

  if (Has(changeForm, "equipmentDump")) {
    auto& equipment = changeForm["equipmentDump"];
    if (Has(equipment, "inv")) {
      DecodeEntries(equipment["inv"], form + " equipment", RawIds::Refuse,
                    notes);
    }
    for (const char* slot : kSpellSlots) {
      if (Has(equipment, slot)) {
        if (auto id = DecodeId(equipment[slot], form + " " + slot,
                               RawIds::Refuse, notes)) {
          equipment[slot] = *id;
        } else {
          equipment.erase(slot);
        }
      }
    }
  }

  if (Has(changeForm, "learnedSpells")) {
    auto kept = nlohmann::json::array();
    for (auto& spell : changeForm["learnedSpells"]) {
      if (auto id =
            DecodeId(spell, form + " learned spell", RawIds::Refuse, notes)) {
        kept.push_back(*id);
      }
    }
    changeForm["learnedSpells"] = std::move(kept);
  }

  if (Has(changeForm, "learnedEnchantments")) {
    auto kept = nlohmann::json::array();
    for (auto& effect : changeForm["learnedEnchantments"]) {
      if (auto id = DecodeId(effect, form + " learned enchantment",
                             RawIds::Refuse, notes)) {
        kept.push_back(*id);
      }
    }
    changeForm["learnedEnchantments"] = std::move(kept);
  }

  if (Has(changeForm, "appearanceDump")) {
    auto& appearance = changeForm["appearanceDump"];
    for (const char* key : { "raceId", "headTextureSetId" }) {
      if (Has(appearance, key)) {
        // A race or a face texture has no stand-in: 0 is none, and the
        // character is shown as the game shows a character with none.
        appearance[key] =
          DecodeId(appearance[key], form + " " + key, RawIds::Refuse, notes)
            .value_or(0);
      }
    }
    if (Has(appearance, "headpartIds")) {
      auto kept = nlohmann::json::array();
      for (auto& part : appearance["headpartIds"]) {
        if (auto id =
              DecodeId(part, form + " head part", RawIds::Refuse, notes)) {
          kept.push_back(*id);
        }
      }
      appearance["headpartIds"] = std::move(kept);
    }
  }

  if (Has(changeForm, "effects")) {
    auto kept = nlohmann::json::array();
    for (auto& effect : changeForm["effects"]) {
      if (Has(effect, "effectId")) {
        auto id = DecodeId(effect["effectId"], form + " active effect",
                           RawIds::Refuse, notes);
        if (!id) {
          continue;
        }
        effect["effectId"] = *id;
      }
      kept.push_back(std::move(effect));
    }
    changeForm["effects"] = std::move(kept);
  }

  if (Has(changeForm, "pickupExtra")) {
    DecodeExtra(changeForm["pickupExtra"], false, form + " pickupExtra",
                RawIds::Refuse, notes);
  }

  if (Has(changeForm, "owner")) {
    // An owner from a forgotten plugin is gone: the reference is owned as
    // the load order has it again.
    if (auto id = DecodeId(changeForm["owner"], form + " owner",
                           RawIds::Refuse, notes)) {
      changeForm["owner"] = *id;
    } else {
      changeForm.erase("owner");
    }
  }
  return Form::Keep;
}
