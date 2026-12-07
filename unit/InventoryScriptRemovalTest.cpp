#include "Inventory.h"
#include <catch2/catch_all.hpp>
#include <cstdint>
#include <limits>
#include <vector>

// Thornswood #8390. A game script's RemoveItem counted every stack of an
// item (GetItemCount), named, tempered and worn ones included, but asked
// only the plain stack for that many, so with 3 plain and 5 named a removal
// of 5 or of all was refused and nothing was taken.
// Inventory::StacksForScriptRemoval says which stacks it takes: the plain
// ones first, then the unworn others, then worn ones.

namespace {
constexpr uint32_t kIronSword = 0x12eb7;
constexpr uint32_t kGold = 0xf;

Inventory::Entry Named(uint32_t count)
{
  Inventory::Entry e(kIronSword, count);
  e.name = "Old Sword";
  return e;
}

Inventory::Entry Worn(uint32_t count)
{
  Inventory::Entry e(kIronSword, count);
  e.SetWorn(Inventory::Worn::Right);
  return e;
}

Inventory PlainAndNamed()
{
  Inventory pack;
  pack.AddItems({ Named(5), { kGold, 7 }, { kIronSword, 3 } });
  return pack;
}
}

TEST_CASE("A script removal past the plain stack takes the named one too",
          "[Inventory][Thornswood8390]")
{
  auto pack = PlainAndNamed();
  REQUIRE(pack.GetItemCount(kIronSword) == 8);

  const auto taken = pack.StacksForScriptRemoval(kIronSword, 5, false);
  REQUIRE(taken ==
          std::vector<Inventory::Entry>{ { kIronSword, 3 }, Named(2) });

  REQUIRE_NOTHROW(pack.RemoveItems(taken));
  REQUIRE(pack.GetItemCount(kIronSword) == 3);
  REQUIRE(pack.entries ==
          std::vector<Inventory::Entry>{ Named(3), { kGold, 7 } });
}

TEST_CASE("A script removal of all takes every stack of the item",
          "[Inventory][Thornswood8390]")
{
  auto pack = PlainAndNamed();
  const auto taken =
    pack.StacksForScriptRemoval(kIronSword, Inventory::kAllOfIt, false);
  REQUIRE(taken ==
          std::vector<Inventory::Entry>{ { kIronSword, 3 }, Named(5) });
  pack.RemoveItems(taken);
  REQUIRE(pack.GetItemCount(kIronSword) == 0);
  REQUIRE(pack.GetItemCount(kGold) == 7);
}

TEST_CASE("A script removal the plain stack covers leaves the named one",
          "[Inventory][Thornswood8390]")
{
  const auto pack = PlainAndNamed();
  REQUIRE(pack.StacksForScriptRemoval(kIronSword, 2, false) ==
          std::vector<Inventory::Entry>{ { kIronSword, 2 } });
}

TEST_CASE("A script removal takes a worn piece last",
          "[Inventory][Thornswood8390]")
{
  Inventory pack;
  pack.entries = { Worn(1), Named(1), { kIronSword, 1 } };
  REQUIRE(pack.StacksForScriptRemoval(kIronSword, 2, false) ==
          std::vector<Inventory::Entry>{ { kIronSword, 1 }, Named(1) });
  REQUIRE(
    pack.StacksForScriptRemoval(kIronSword, 3, false) ==
    std::vector<Inventory::Entry>{ { kIronSword, 1 }, Named(1), Worn(1) });
}

TEST_CASE("A script removal past what is held takes what is held",
          "[Inventory][Thornswood8390]")
{
  const auto pack = PlainAndNamed();
  REQUIRE(pack.StacksForScriptRemoval(kIronSword, 100, false) ==
          std::vector<Inventory::Entry>{ { kIronSword, 3 }, Named(5) });
  REQUIRE(pack.StacksForScriptRemoval(0x12345, 1, false).empty());
  REQUIRE(pack.StacksForScriptRemoval(kIronSword, 0, false).empty());
}

TEST_CASE("A script removal to somebody keeps inherited NPC gear",
          "[Inventory][Thornswood8390]")
{
  Inventory::Entry inherited(kIronSword, 2);
  inherited.npcEquipment = true;
  Inventory pack;
  pack.entries = { inherited, Named(1) };
  REQUIRE(pack.StacksForScriptRemoval(kIronSword, Inventory::kAllOfIt, true) ==
          std::vector<Inventory::Entry>{ Named(1) });
  REQUIRE(
    pack.StacksForScriptRemoval(kIronSword, Inventory::kAllOfIt, false) ==
    std::vector<Inventory::Entry>{ inherited, Named(1) });
}

TEST_CASE("A script removal of all takes two full stacks without wrapping",
          "[Inventory][Thornswood8390][Thornswood8355]")
{
  constexpr auto kMost = std::numeric_limits<uint32_t>::max();
  Inventory pack;
  pack.entries = { { kIronSword, kMost }, Named(kMost) };
  const auto taken =
    pack.StacksForScriptRemoval(kIronSword, Inventory::kAllOfIt, false);
  REQUIRE(taken == pack.entries);
  pack.RemoveItems(taken);
  REQUIRE(pack.IsEmpty());
}
