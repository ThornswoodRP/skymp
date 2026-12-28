#pragma once
#include "Inventory.h"

struct Equipment
{
  [[nodiscard]] bool IsSpellEquipped(uint32_t spellFormId) const;

  // THORNSWOOD #6746. What is worn, for one log line: the base ids in hex,
  // an L after a left-hand one, then the spells by hand. Nothing carried
  // but not worn.
  [[nodiscard]] std::string WornList() const;

  // THORNSWOOD PATCH (Thornswood #4707). Gives each entry the name of a
  // stack the server's pack holds of that record, never a name the game
  // reported that the pack has no stack by. `record` is the equipment the
  // server holds now. True when any name changed. Equipment.cpp says why.
  bool TakeNamesFromPack(const Inventory& pack, const Inventory& record);

  // THORNSWOOD (Thornswood #10528, #10529). The server deals what is on a
  // weapon, so an enchantment somebody made and a poison on a blade are the
  // pack's word too: each entry has them as a stack of its record there has
  // them, and has none the pack knows nothing of. True when any was left out.
  bool TakeMagicFromPack(const Inventory& pack);

  // THORNSWOOD (Thornswood #10528). So is what an enchanted weapon has left:
  // each worn one gets the charge of the pack's stack of it nearest to what
  // the game reported. The hands whose game had another charge.
  std::vector<Inventory::Worn> TakeChargeFromPack(const Inventory& pack);

  // TODO: get rid in favor of Serialize
  nlohmann::json ToJson() const;
  static Equipment FromJson(const simdjson::dom::element& element);
  static Equipment FromJson(const nlohmann::json& element);

  template <class Archive>
  void Serialize(Archive& archive)
  {
    archive.Serialize("inv", inv)
      .Serialize("leftSpell", leftSpell)
      .Serialize("rightSpell", rightSpell)
      .Serialize("voiceSpell", voiceSpell)
      .Serialize("instantSpell", instantSpell)
      .Serialize("numChanges", numChanges);
  }

  Inventory inv;
  std::optional<uint32_t> leftSpell;
  std::optional<uint32_t> rightSpell;
  std::optional<uint32_t> voiceSpell;
  std::optional<uint32_t> instantSpell;
  uint32_t numChanges = 0;

  friend bool operator==(const Equipment& lhs, const Equipment& rhs)
  {
    return lhs.inv == rhs.inv && lhs.leftSpell == rhs.leftSpell &&
      lhs.rightSpell == rhs.rightSpell && lhs.voiceSpell == rhs.voiceSpell &&
      lhs.instantSpell == rhs.instantSpell && lhs.numChanges == rhs.numChanges;
  }

  friend bool operator!=(const Equipment& lhs, const Equipment& rhs)
  {
    return !(lhs == rhs);
  }
};
