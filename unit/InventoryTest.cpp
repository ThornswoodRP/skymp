#include "Inventory.h"
#include <catch2/catch_all.hpp>
#include <limits>
#include <stdexcept>

TEST_CASE(
  "RemoveItems in case of multiple entries with the same baseId/extras",
  "[Inventory]")
{
  Inventory inv;
  inv.entries.push_back(Inventory::Entry(0xf, 10));
  inv.entries.push_back(Inventory::Entry(0xf, 10));

  inv.RemoveItems({ Inventory::Entry(0xf, 5) });

  REQUIRE(inv.entries.size() == 2);
  REQUIRE(inv.entries[0].count == 5);
  REQUIRE(inv.entries[1].count == 10);
}

TEST_CASE("Similar entries should be merged if needed to remove items",
          "[Inventory]")
{
  Inventory inv;
  inv.entries.push_back(Inventory::Entry(0xf, 10));
  inv.entries.push_back(Inventory::Entry(0xf, 10));

  inv.RemoveItems({ Inventory::Entry(0xf, 15) });

  REQUIRE(inv.entries.size() == 1);
  REQUIRE(inv.entries[0].count == 5);
}

TEST_CASE("Remove all items from similar entries", "[Inventory]")
{
  Inventory inv;
  inv.entries.push_back(Inventory::Entry(0xf, 10));
  inv.entries.push_back(Inventory::Entry(0xf, 10));

  inv.RemoveItems({ Inventory::Entry(0xf, 20) });

  REQUIRE(inv.entries.size() == 0);
}

TEST_CASE("Remove all items from a single entry", "[Inventory]")
{
  Inventory inv;
  inv.entries.push_back(Inventory::Entry(0xf, 10));

  inv.RemoveItems({ Inventory::Entry(0xf, 10) });

  REQUIRE(inv.entries.size() == 0);
}

TEST_CASE("Not enough items to remove", "[Inventory]")
{
  Inventory inv;
  inv.entries.push_back(Inventory::Entry(0xf, 10));
  inv.entries.push_back(Inventory::Entry(0xf, 9));

  REQUIRE_THROWS_AS(inv.RemoveItems({ Inventory::Entry(0xf, 20) }),
                    std::runtime_error);
}

TEST_CASE("AddItems adds every entry after one that stacks", "[Inventory]")
{
  Inventory inv;
  inv.AddItem(0xa, 1);

  inv.AddItems({ Inventory::Entry(0xa, 1), Inventory::Entry(0xb, 1),
                 Inventory::Entry(0xc, 1) });

  REQUIRE(inv.entries.size() == 3);
  REQUIRE(inv.GetItemCount(0xa) == 2);
  REQUIRE(inv.GetItemCount(0xb) == 1);
  REQUIRE(inv.GetItemCount(0xc) == 1);
}

TEST_CASE("AddItems stacks entries that repeat within one call", "[Inventory]")
{
  Inventory inv;

  inv.AddItems({ Inventory::Entry(0xa, 2), Inventory::Entry(0xb, 1),
                 Inventory::Entry(0xa, 3) });

  REQUIRE(inv.entries.size() == 2);
  REQUIRE(inv.GetItemCount(0xa) == 5);
  REQUIRE(inv.GetItemCount(0xb) == 1);
}

TEST_CASE("AddItems refuses a stack past its limit and changes nothing",
          "[Inventory]")
{
  constexpr uint32_t kMax = std::numeric_limits<uint32_t>::max();
  Inventory inv;
  inv.AddItem(0xa, kMax - 1);

  REQUIRE(inv.CanAddItems({ Inventory::Entry(0xa, 1) }));
  REQUIRE_FALSE(
    inv.CanAddItems({ Inventory::Entry(0xb, 1), Inventory::Entry(0xa, 2) }));
  REQUIRE_THROWS_AS(
    inv.AddItems({ Inventory::Entry(0xb, 1), Inventory::Entry(0xa, 2) }),
    std::runtime_error);

  REQUIRE(inv.entries.size() == 1);
  REQUIRE(inv.GetItemCount(0xa) == kMax - 1);
  REQUIRE(inv.GetItemCount(0xb) == 0);

  inv.AddItems({ Inventory::Entry(0xa, 1) });
  REQUIRE(inv.GetItemCount(0xa) == kMax);
}

namespace {
Inventory::Entry Named(uint32_t baseId, uint32_t count, const char* name)
{
  Inventory::ExtraData extra;
  extra.name = name;
  return Inventory::Entry(baseId, count, extra);
}
}

TEST_CASE("A drop selects exactly the named stack (Thornswood #4566)",
          "[Inventory][NamedDrop]")
{
  constexpr uint32_t base = 0x1234;
  auto first = Named(base, 3, "Notes (book 123456789001)");
  auto other = Named(base, 2, "Notes (book 123456789002)");
  other.owner = 0xff000101;
  Inventory inv;
  inv.entries = { first, other };
  REQUIRE_FALSE(inv.ResolveDrop(base, 1));
  REQUIRE_FALSE(inv.ResolveDrop(base, 3));
  REQUIRE_FALSE(inv.ResolveDrop(base, 1, ""));
  REQUIRE_FALSE(inv.ResolveDrop(base, 1, "Notes"));
  REQUIRE_FALSE(inv.ResolveDrop(base + 1, 1, other.name));
  REQUIRE_FALSE(inv.ResolveDrop(base, 0, other.name));
  REQUIRE_FALSE(inv.ResolveDrop(base, 3, other.name));

  auto expected = other;
  expected.count = 1;
  REQUIRE(inv.ResolveDrop(base, 1, other.name) == expected);
  inv.entries.push_back(Inventory::Entry(base, 1));
  REQUIRE(inv.ResolveDrop(base, 1) == Inventory::Entry(base, 1));
  REQUIRE(inv.ResolveDrop(base, 1, other.name) == expected);
  auto sameName = other;
  sameName.owner.reset();
  inv.entries.push_back(sameName);
  REQUIRE_FALSE(inv.ResolveDrop(base, 1, other.name));
}

TEST_CASE("The one visible drop stack can include a referenced copy",
          "[Inventory][NamedDrop]")
{
  auto piece = Named(0x1234, 1, "Notes (book 123456789001)");
  auto ref = piece;
  ref.reference = 0xff000101;
  Inventory inv;
  inv.entries = { ref, piece };
  auto both = inv.ResolveDrop(piece.baseId, 2, piece.name);
  REQUIRE(both.has_value());
  REQUIRE_FALSE(both->reference);
  REQUIRE(inv.ResolveDrop(piece.baseId, 2) == both);
  const auto picked = inv.ResolveReferences({ *both });
  REQUIRE(picked.size() == 2);
  REQUIRE(picked[0] == piece);
  REQUIRE(picked[1] == ref);
}

TEST_CASE("ResolveRemoval takes the plain stack first, then stacks that "
          "differ only in their name, in order (Thornswood #3163)",
          "[Inventory]")
{
  Inventory inv;
  inv.entries.push_back(Named(0xf, 2, "Venison (6 days left)"));
  inv.entries.push_back(Inventory::Entry(0xf, 1));
  inv.entries.push_back(Named(0xf, 5, "Venison (3 days left)"));
  const Inventory before = inv;

  auto taken = inv.ResolveRemoval({ Inventory::Entry(0xf, 4) });

  REQUIRE(inv == before);
  REQUIRE(taken.size() == 3);
  REQUIRE(taken[0] == Inventory::Entry(0xf, 1));
  REQUIRE(taken[1] == Named(0xf, 2, "Venison (6 days left)"));
  REQUIRE(taken[2] == Named(0xf, 1, "Venison (3 days left)"));

  inv.RemoveItems(taken);
  REQUIRE(inv.entries.size() == 1);
  REQUIRE(inv.entries[0] == Named(0xf, 4, "Venison (3 days left)"));
}

TEST_CASE("ResolveRemoval never takes a stack that differs in more than its "
          "name (Thornswood #3163)",
          "[Inventory]")
{
  Inventory inv;
  Inventory::ExtraData tempered;
  tempered.health = 1.1f;
  inv.entries.push_back(Inventory::Entry(0xf, 3, tempered));
  Inventory::Entry worn = Named(0xf, 1, "Iron Sword (85%)");
  worn.SetWorn(Inventory::Worn::Right);
  inv.entries.push_back(worn);
  inv.entries.push_back(Named(0xf, 1, "Iron Sword (90%)"));

  REQUIRE_THROWS_AS(inv.ResolveRemoval({ Inventory::Entry(0xf, 2) }),
                    std::runtime_error);
  auto taken = inv.ResolveRemoval({ Inventory::Entry(0xf, 1) });
  REQUIRE(taken.size() == 1);
  REQUIRE(taken[0] == Named(0xf, 1, "Iron Sword (90%)"));
}

TEST_CASE("ResolveRemoval counts one item named twice against the same "
          "stacks, and an exact named entry takes its own stack first "
          "(Thornswood #3163)",
          "[Inventory]")
{
  Inventory inv;
  inv.entries.push_back(Inventory::Entry(0xf, 1));
  inv.entries.push_back(Named(0xf, 2, "Bread (12 days left)"));

  REQUIRE_THROWS_AS(
    inv.ResolveRemoval({ Inventory::Entry(0xf, 2), Inventory::Entry(0xf, 2) }),
    std::runtime_error);

  auto taken = inv.ResolveRemoval(
    { Named(0xf, 1, "Bread (12 days left)"), Inventory::Entry(0xf, 2) });
  REQUIRE(taken.size() == 2);
  REQUIRE(taken[0] == Named(0xf, 2, "Bread (12 days left)"));
  REQUIRE(taken[1] == Inventory::Entry(0xf, 1));
}

TEST_CASE("ResolveRemoval takes a wanted entry that carries a name off that "
          "stack alone (Thornswood #4608)",
          "[Inventory]")
{
  Inventory inv;
  inv.entries.push_back(Inventory::Entry(0xf, 1));
  inv.entries.push_back(Named(0xf, 1, "Iron Sword (90%)"));
  inv.entries.push_back(Named(0xf, 1, "Iron Sword (85%)"));

  auto taken = inv.ResolveRemoval({ Named(0xf, 1, "Iron Sword (85%)") });
  REQUIRE(taken.size() == 1);
  REQUIRE(taken[0] == Named(0xf, 1, "Iron Sword (85%)"));

  // Neither the plain sword nor another name stands in for it.
  REQUIRE_THROWS_AS(inv.ResolveRemoval({ Named(0xf, 2, "Iron Sword (85%)") }),
                    std::runtime_error);
  REQUIRE_THROWS_AS(inv.ResolveRemoval({ Named(0xf, 1, "Iron Sword (50%)") }),
                    std::runtime_error);
}

namespace {
Inventory::Entry OwnItem(uint32_t baseId, uint32_t reference)
{
  Inventory::ExtraData extra;
  extra.reference = reference;
  return Inventory::Entry(baseId, 1, extra);
}
}

TEST_CASE("An item with its own reference is taken after the plain stack, "
          "kept through a gamemode write and never shown (Thornswood #8404)",
          "[Inventory]")
{
  constexpr uint32_t kItemRef = 0xff000001;
  Inventory inv;
  inv.AddItems({ Inventory::Entry(0xf, 2), OwnItem(0xf, kItemRef) });
  REQUIRE(inv.entries.size() == 2);
  REQUIRE(inv.References() == std::vector<uint32_t>{ kItemRef });

  // A plain entry takes the plain stack first, then the item.
  auto taken = inv.ResolveReferences({ Inventory::Entry(0xf, 2) });
  REQUIRE(taken.size() == 1);
  REQUIRE(taken[0] == Inventory::Entry(0xf, 2));
  taken = inv.ResolveReferences({ Inventory::Entry(0xf, 3) });
  REQUIRE(taken.size() == 2);
  REQUIRE(taken[0] == Inventory::Entry(0xf, 2));
  REQUIRE(taken[1] == OwnItem(0xf, kItemRef));
  REQUIRE_THROWS_AS(inv.ResolveReferences({ Inventory::Entry(0xf, 4) }),
                    std::runtime_error);
  taken = inv.ResolveRemoval({ Inventory::Entry(0xf, 3) });
  REQUIRE(taken.size() == 2);
  REQUIRE(taken[1] == OwnItem(0xf, kItemRef));

  // The gamemode and clients see the items, not the reference.
  // One stack, as the game shows it.
  auto shown = inv.WithoutReferences();
  REQUIRE(shown.entries.size() == 1);
  REQUIRE(shown.entries[0] == Inventory::Entry(0xf, 3));
  REQUIRE_THROWS_AS(Inventory::FromGamemodeJson(inv.ToJson()),
                    std::runtime_error);

  // A write that still holds the item keeps its reference on it.
  Inventory written;
  written.AddItems({ Inventory::Entry(0xf, 2) });
  auto kept = Inventory::KeepReferences(inv, written);
  REQUIRE(kept.GetItemCount(0xf) == 2);
  REQUIRE(kept.WithoutReferences().ToJson() == written.ToJson());
  // What the gamemode reads and writes back unchanged keeps it too.
  REQUIRE(Inventory::KeepReferences(inv, shown).ToJson() == inv.ToJson());
  REQUIRE(kept.References() == std::vector<uint32_t>{ kItemRef });
  REQUIRE(Inventory::ReferencesGone(inv, kept).entries.empty());

  // A write that no longer holds it leaves the reference out, for the
  // other side of a trade to keep.
  auto none = Inventory::KeepReferences(inv, Inventory());
  REQUIRE(none.entries.empty());
  auto gone = Inventory::ReferencesGone(inv, none);
  REQUIRE(gone.entries.size() == 1);
  REQUIRE(gone.entries[0] == OwnItem(0xf, kItemRef));
  Inventory other;
  other.AddItems({ Inventory::Entry(0xf, 1) });
  auto received = Inventory::KeepReferences(gone, other);
  REQUIRE(received.entries.size() == 1);
  REQUIRE(received.entries[0] == OwnItem(0xf, kItemRef));

  // Saved with the pack: JSON round trip keeps it.
  REQUIRE(Inventory::FromJson(inv.ToJson()).References() ==
          std::vector<uint32_t>{ kItemRef });
}
