#pragma once
#include <cstdint>
#include <limits>
#include <nlohmann/json.hpp>
#include <optional>
#include <simdjson.h>
#include <string>
#include <tuple>
#include <type_traits>
#include <vector>

class BitStreamInputArchive;
class BitStreamOutputArchive;

class Inventory
{
public:
  enum class Worn
  {
    None = 0,
    Right,
    Left
  };

  // Doesn't parse extra data currently
  template <class Archive>
  void Serialize(Archive& archive)
  {
    archive.Serialize("entries", entries);
  }

  // TODO: get rid of this in favor of Serialize
  nlohmann::json ToJson() const;
  static Inventory FromJson(const simdjson::dom::element& element);
  static Inventory FromJson(const nlohmann::json& j);

  // THORNSWOOD PATCH (Thornswood #5819). A pack the gamemode writes
  // (mp.set(id, 'inventory', ...), mp.setInventoriesTogether): FromJson,
  // which refuses a number its field cannot hold, and then every entry must
  // name an item and hold at least one of it, so each count is a whole
  // number from 1 to 4294967295. Throws std::runtime_error for anything
  // else; the caller has written nothing yet, so nothing changes.
  static Inventory FromGamemodeJson(const nlohmann::json& j);

  /*
    THORNSWOOD PATCH (Thornswood #1649). A made thing, kept as what it is.

    A potion brewed at a lab is a form the brewing game made while it ran
    (above 0xff000000). The id means nothing to the next session or to any
    other client, so the server keeps the bottle by its contents instead:
    each effect's magic effect record (MGEF, a global form id), magnitude,
    area and duration, the name the game gave it and whether it is a
    poison. The client builds a form from this on arrival (createMadePotion)
    and the server applies these effects when it is drunk.

    An entry carrying `made` has the base id MadeBaseId(made): the same
    contents always get the same id, so two bottles of the same brew stack
    wherever they are, whoever brewed them, in every session.
  */
  struct MadeEffect
  {
    template <class Archive>
    void Serialize(Archive& archive)
    {
      archive.Serialize("effectId", effectId)
        .Serialize("magnitude", magnitude)
        .Serialize("area", area)
        .Serialize("duration", duration);
    }

    uint32_t effectId = 0;
    float magnitude = 0.f;
    uint32_t area = 0;
    uint32_t duration = 0;

    friend bool operator==(const MadeEffect& lhs, const MadeEffect& rhs)
    {
      return std::tie(lhs.effectId, lhs.magnitude, lhs.area, lhs.duration) ==
        std::tie(rhs.effectId, rhs.magnitude, rhs.area, rhs.duration);
    }
  };

  struct Made
  {
    template <class Archive>
    void Serialize(Archive& archive)
    {
      archive.Serialize("name", name)
        .Serialize("poison", poison)
        .Serialize("effects", effects);
    }

    std::string name;
    bool poison = false;
    std::vector<MadeEffect> effects;

    friend bool operator==(const Made& lhs, const Made& rhs)
    {
      return std::tie(lhs.name, lhs.poison, lhs.effects) ==
        std::tie(rhs.name, rhs.poison, rhs.effects);
    }
    friend bool operator!=(const Made& lhs, const Made& rhs)
    {
      return !(lhs == rhs);
    }
  };

  // The base id an entry carrying `made` has. In 0xff800000..0xffffffff,
  // the top half of the runtime range: a game session hands out its own
  // runtime ids from the bottom of that range upwards, one at a time, and
  // never gets near the top, so the client can give the form it builds this
  // very id. FNV-1a over the canonical text of `made` (Made::Canonical).
  static constexpr uint32_t kMadeIdFirst = 0xff800000;
  static uint32_t MadeBaseId(const Made& made);

  // Magnitudes are kept to two decimals so the same brew made twice is the
  // same text, and the text survives a JSON round trip. Made::Round applies
  // that, Canonical writes the text the id is hashed from.
  static void Round(Made& made);
  static std::string Canonical(const Made& made);

  /*
    THORNSWOOD PATCH (Thornswood #4513). A made enchantment, kept as what it
    is.

    An enchantment put on a piece at an arcane enchanter is a form the
    enchanting game made while it ran (above 0xff000000), the same as a
    brewed bottle (#1649), so its id means nothing to the next session or to
    any other client. The server keeps it by its contents instead: whether
    it goes on a weapon or on armour, and each effect's magic effect record
    (MGEF), magnitude, area and duration. The entry carrying it names the
    enchantment by MadeEnchantmentId(it) in enchantmentId, so the same
    contents always get the same id, and the client builds an enchantment
    from this under that id when the entry arrives
    (createMadeEnchantment). The piece itself keeps its own record.
  */
  struct MadeEnchantment
  {
    template <class Archive>
    void Serialize(Archive& archive)
    {
      archive.Serialize("weapon", weapon).Serialize("effects", effects);
    }

    bool weapon = false;
    std::vector<MadeEffect> effects;

    friend bool operator==(const MadeEnchantment& lhs,
                           const MadeEnchantment& rhs)
    {
      return std::tie(lhs.weapon, lhs.effects) ==
        std::tie(rhs.weapon, rhs.effects);
    }
    friend bool operator!=(const MadeEnchantment& lhs,
                           const MadeEnchantment& rhs)
    {
      return !(lhs == rhs);
    }
  };

  // The enchantment id an entry carrying madeEnchantment has, in the same
  // made range as MadeBaseId and hashed the same way, over its own canonical
  // text ("weapon-enchantment|..." or "armour-enchantment|..."), which no
  // bottle's text can be.
  static uint32_t MadeEnchantmentId(const MadeEnchantment& enchantment);
  static void Round(MadeEnchantment& enchantment);
  static std::string Canonical(const MadeEnchantment& enchantment);

  class ExtraData
  {
  public:
    template <class Archive>
    void Serialize(Archive& archive)
    {
      archive.Serialize("health", health)
        .Serialize("enchantmentId", enchantmentId)
        .Serialize("maxCharge", maxCharge)
        .Serialize("removeEnchantmentOnUnequip", removeEnchantmentOnUnequip)
        .Serialize("chargePercent", chargePercent)
        .Serialize("name", name)
        .Serialize("soul", soul)
        .Serialize("poisonId", poisonId)
        .Serialize("poisonCount", poisonCount)
        .Serialize("worn", worn_)
        .Serialize("wornLeft", wornLeft)
        .Serialize("made", made)
        .Serialize("madeEnchantment", madeEnchantment)
        .Serialize("owner", owner)
        .Serialize("madePoison", madePoison);
      // Provenance stays on the server and in JSON saves. It is not part of
      // the client protocol: ordinary entries keep their existing wire layout.
      if constexpr (!std::is_same_v<Archive, BitStreamInputArchive> &&
                    !std::is_same_v<Archive, BitStreamOutputArchive>) {
        archive.Serialize("npcEquipment", npcEquipment);
        archive.Serialize("reference", reference);
      }
    }

    std::optional<float> health;
    std::optional<uint32_t> enchantmentId;
    std::optional<float> maxCharge;
    std::optional<bool> removeEnchantmentOnUnequip;
    std::optional<float> chargePercent;
    std::optional<std::string> name;
    std::optional<uint8_t> soul;
    std::optional<uint32_t> poisonId;
    std::optional<uint32_t> poisonCount;
    std::optional<bool> worn_;
    std::optional<bool> wornLeft;
    std::optional<Made> made; // Thornswood #1649, see Made above
    // Thornswood #4513, see MadeEnchantment above. enchantmentId is then
    // MadeEnchantmentId of it.
    std::optional<MadeEnchantment> madeEnchantment;
    // Inherited NPC gear is owned for combat and appearance, never body loot.
    // Ordinary script assignments have no marker and remain separate stacks.
    std::optional<bool> npcEquipment;
    // THORNSWOOD (Thornswood #8404). The form id of the item's own reference,
    // for an item that is one (a quest made it, Thornswood #8375): the game
    // keeps such an item a reference while it sits in an inventory, so a
    // quest alias holds it wherever it goes. One item each (count 1). The
    // server's own: saved, never sent to a client and never shown to or
    // taken from the gamemode (WithoutReferences, KeepReferences).
    std::optional<uint32_t> reference;
    /*
      THORNSWOOD (Thornswood #9080). Who the item was taken from, when it
      was taken from somebody: the form id of an NPC_ or a FACT of the load
      order (the owner the game writes on a reference or a cell), or of a
      character (0xff000000 and up). None when it is the holder's own. The
      game's stolen mark: the server works it out at each take and pickup
      (MpObjectReference::OwnerOfTaken), keeps it with the item wherever it
      goes, saves it, and sends it to the client the way a temper or a
      poison goes, so the client marks exactly these items stolen and keeps
      the mark over a logout. It goes when the owner takes it back. A
      client names an owner only as its game holds it, so what a client
      sends is matched to the stack it means (MatchClientStack) and never
      trusted as the owner.
    */
    std::optional<uint32_t> owner;
    // THORNSWOOD (Thornswood #10529). What is in the poison on the blade when
    // somebody brewed it, see Made above. poisonId is then MadeBaseId of it:
    // the bottle is gone, and no plugin has a record of it.
    std::optional<Made> madePoison;
  };

  class Entry : public ExtraData
  {
  public:
    template <class Archive>
    void Serialize(Archive& archive)
    {
      archive.Serialize("baseId", baseId).Serialize("count", count);

      ExtraData::Serialize(archive);
    }

    Entry();
    Entry(uint32_t baseId_, uint32_t count_,
          const ExtraData& extraData_ = ExtraData());

    uint32_t baseId = 0;
    uint32_t count = 0;

    // TODO: get rid of this in favor of Serialize
    static Entry FromJson(const simdjson::dom::element& e);

    Worn GetWorn() const;
    void SetWorn(Worn worn);
    bool EqualExceptCount(const Entry& other) const;
    // THORNSWOOD (Thornswood #10528). How far apart the charge left on the two
    // is. None is a full weapon, 0 an empty one (WeaponCharge.h).
    float ChargeApart(const Entry& other) const;

    friend bool operator==(const Entry& lhs, const Entry& rhs)
    {
      return lhs.EqualExceptCount(rhs) && lhs.count == rhs.count;
    }

    friend bool operator!=(const Entry& lhs, const Entry& rhs)
    {
      return !(lhs == rhs);
    }
  };

  // AddItems refuses, with std::runtime_error and nothing changed, an add
  // that would take a stack past what Entry::count holds. CanAddItems says
  // beforehand whether it would, for callers that take something first.
  Inventory& AddItem(uint32_t baseId, uint32_t count);
  Inventory& AddItems(const std::vector<Entry>& entries);
  bool CanAddItems(const std::vector<Entry>& entries) const;
  Inventory& RemoveItems(const std::vector<Entry>& entries);

  /*
    THORNSWOOD PATCH (Thornswood #3163). The stacks a removal that names
    only what an item is would take, for the removals the client asks for by
    a base id alone: eating or drinking one, and a craft's inputs.

    Each wanted entry takes from the stacks that match it exactly first,
    then from the stacks that differ from it only in their name, in the
    order they sit. So a named entry (food carrying its days left, "Venison
    (6 days left)") can be eaten and cooked, while a stack that differs in
    anything else (worn, tempered, enchanted, poisoned, a soul) is still
    never taken for it. The answer is the stacks to take, each with its own
    extra and the count to take from it, to hand to RemoveItems; nothing
    here changes the inventory. Throws std::runtime_error, with
    RemoveItems's words, when the stacks it may take hold too few.

    THORNSWOOD PATCH (Thornswood #4608). A wanted entry that carries a name
    names its stack, and takes from that stack alone: the client says which
    piece went on an arcane enchanter ("Iron Sword (85%)" and not the plain
    sword beside it), and taking another stack in its place would spend the
    wrong piece. Only an entry that names no stack goes on to the others.
  */
  std::vector<Entry> ResolveRemoval(const std::vector<Entry>& wanted) const;

  /*
    THORNSWOOD (Thornswood #9080). The stack a client means.

    A client reads an item's owner off its game, which names a character
    by a form of its own and may have marked a take as the game sees the
    place, so the owner in what it sends says only whether its game had the
    item marked. asked with the owner of the stack of this inventory it
    means: one equal to it in everything else, with as many as it asks for,
    marked or not as asked when there is such a stack; else asked as it is,
    which the move that follows then refuses as it refuses any stack this
    does not hold. Changes nothing.

    Thornswood #10528: the charge a weapon has left is the server's word in
    the same way. The game takes its own cost off at blows the server never
    counted, so of the stacks that fit, the one with the nearest charge is
    meant, and asked gets its charge.
  */
  Entry MatchClientStack(const Entry& asked) const;

  // Thornswood #4566. The selected stack as the client sees it. Only a
  // legacy drop can leave out the name. ResolveReferences then supplies
  // the individual items behind the stack, as for a container transfer.
  std::optional<Entry> ResolveDrop(
    uint32_t baseId, uint32_t count,
    const std::optional<std::string>& name = std::nullopt) const;

  /*
    THORNSWOOD (Thornswood #8404). Items with their own reference.

    A client and the gamemode name an item by what it is, never by its
    reference (Entry::reference is the server's own), so the server keeps
    the reference with the item the way it keeps a name: a wanted entry
    that names no reference takes the stacks that match it exactly first,
    then the items that differ from it only in their reference
    (ResolveReferences, and ResolveRemoval's last pass). What a client or
    the gamemode is shown has no references, each such item counted in the
    stack of its kind as the game shows it (WithoutReferences), and a pack
    the gamemode writes keeps each reference the pack held while it still
    holds that item (KeepReferences).
  */
  std::vector<Entry> ResolveReferences(const std::vector<Entry>& wanted) const;
  Inventory WithoutReferences() const;
  // One entry as the gamemode is shown it in mp.get(id, 'inventory'), for the
  // events that name a stack (onTakeItem, onPutItem).
  static nlohmann::json EntryToGamemodeJson(const Entry& entry);
  std::vector<uint32_t> References() const;

  // written with every reference of before that it lacks given back to an
  // item of written that differs only in having none (or, failing that,
  // also in its name), taken from the first such stack (one item split off
  // it); a reference whose item written no longer holds is left out. What
  // the gamemode writes names no reference (FromGamemodeJson and
  // MpObjectReference::ValidateTransactionInventory refuse one).
  static Inventory KeepReferences(const Inventory& before,
                                  const Inventory& written);
  // The items with their own reference that before holds and after does
  // not: what a change gave up, for the other side of a trade to keep
  // (KeepReferences with this as before).
  static Inventory ReferencesGone(const Inventory& before,
                                  const Inventory& after);

  /*
    THORNSWOOD PATCH (Thornswood #8390). The stacks a game script's
    RemoveItem takes: up to count of baseId (all of it for kAllOfIt), from
    every stack GetItemCount counts. Plain stacks go first, then the other
    stacks nobody wears (named, tempered, enchanted, poisoned, a soul), then
    worn ones, each pass in the order the stacks sit, so a removal the plain
    stacks cover leaves every named and worn piece where it is. With
    keepNpcEquipment, stacks marked npcEquipment are left out, as
    MpObjectReference::RemoveItems refuses to give them to anybody. Asking
    for more than there is takes what there is. The answer is the stacks to
    take, each with its own extra and the count to take from it, to hand to
    RemoveItems; nothing here changes the inventory.
  */
  static constexpr uint64_t kAllOfIt = std::numeric_limits<uint64_t>::max();
  std::vector<Entry> StacksForScriptRemoval(uint32_t baseId, uint64_t count,
                                            bool keepNpcEquipment) const;

  bool HasItem(uint32_t baseId) const;

  // THORNSWOOD PATCH (Thornswood #8355). Each stack holds at most what
  // Entry::count holds, but a pack can hold several stacks of one item
  // (AddItems keeps stacks that differ in anything but their count apart,
  // and FromJson keeps every stack it reads), so their sum can pass it. The
  // counts below are summed and answered in 64 bits, which no sum of
  // 32-bit stacks in one pack can pass, so they never wrap.
  uint64_t GetItemCount(uint32_t baseId) const;
  uint64_t GetTotalItemCount() const;
  bool IsEmpty() const;

  std::vector<Entry> entries;

  friend bool operator==(const Inventory& lhs, const Inventory& rhs)
  {
    return lhs.entries == rhs.entries;
  }

  friend bool operator!=(const Inventory& lhs, const Inventory& rhs)
  {
    return !(lhs == rhs);
  }
};
