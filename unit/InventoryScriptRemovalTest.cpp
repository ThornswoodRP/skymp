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
constexpr uint32_t kRemovalSword = 0x12eb7;
constexpr uint32_t kRemovalGold = 0xf;

Inventory::Entry NamedSword(uint32_t count)
{
  Inventory::Entry e(kRemovalSword, count);
  e.name = "Old Sword";
  return e;
}

Inventory::Entry WornSword(uint32_t count)
{
  Inventory::Entry e(kRemovalSword, count);
  e.SetWorn(Inventory::Worn::Right);
  return e;
}

Inventory PlainAndNamedPack()
{
  Inventory pack;
  pack.AddItems({ NamedSword(5), { kRemovalGold, 7 }, { kRemovalSword, 3 } });
  return pack;
}
}

TEST_CASE("A script removal past the plain stack takes the named one too",
          "[Inventory][Thornswood8390]")
{
  auto pack = PlainAndNamedPack();
  REQUIRE(pack.GetItemCount(kRemovalSword) == 8);

  const auto taken = pack.StacksForScriptRemoval(kRemovalSword, 5, false);
  REQUIRE(
    taken ==
    std::vector<Inventory::Entry>{ { kRemovalSword, 3 }, NamedSword(2) });

  REQUIRE_NOTHROW(pack.RemoveItems(taken));
  REQUIRE(pack.GetItemCount(kRemovalSword) == 3);
  REQUIRE(pack.entries ==
          std::vector<Inventory::Entry>{ NamedSword(3), { kRemovalGold, 7 } });
}

TEST_CASE("A script removal of all takes every stack of the item",
          "[Inventory][Thornswood8390]")
{
  auto pack = PlainAndNamedPack();
  const auto taken =
    pack.StacksForScriptRemoval(kRemovalSword, Inventory::kAllOfIt, false);
  REQUIRE(
    taken ==
    std::vector<Inventory::Entry>{ { kRemovalSword, 3 }, NamedSword(5) });
  pack.RemoveItems(taken);
  REQUIRE(pack.GetItemCount(kRemovalSword) == 0);
  REQUIRE(pack.GetItemCount(kRemovalGold) == 7);
}

TEST_CASE("A script removal the plain stack covers leaves the named one",
          "[Inventory][Thornswood8390]")
{
  const auto pack = PlainAndNamedPack();
  REQUIRE(pack.StacksForScriptRemoval(kRemovalSword, 2, false) ==
          std::vector<Inventory::Entry>{ { kRemovalSword, 2 } });
}

TEST_CASE("A script removal takes a worn piece last",
          "[Inventory][Thornswood8390]")
{
  Inventory pack;
  pack.entries = { WornSword(1), NamedSword(1), { kRemovalSword, 1 } };
  REQUIRE(
    pack.StacksForScriptRemoval(kRemovalSword, 2, false) ==
    std::vector<Inventory::Entry>{ { kRemovalSword, 1 }, NamedSword(1) });
  REQUIRE(pack.StacksForScriptRemoval(kRemovalSword, 3, false) ==
          std::vector<Inventory::Entry>{
            { kRemovalSword, 1 }, NamedSword(1), WornSword(1) });
}

TEST_CASE("A script removal past what is held takes what is held",
          "[Inventory][Thornswood8390]")
{
  const auto pack = PlainAndNamedPack();
  REQUIRE(
    pack.StacksForScriptRemoval(kRemovalSword, 100, false) ==
    std::vector<Inventory::Entry>{ { kRemovalSword, 3 }, NamedSword(5) });
  REQUIRE(pack.StacksForScriptRemoval(0x12345, 1, false).empty());
  REQUIRE(pack.StacksForScriptRemoval(kRemovalSword, 0, false).empty());
}

TEST_CASE("A script removal to somebody keeps inherited NPC gear",
          "[Inventory][Thornswood8390]")
{
  Inventory::Entry inherited(kRemovalSword, 2);
  inherited.npcEquipment = true;
  Inventory pack;
  pack.entries = { inherited, NamedSword(1) };
  REQUIRE(
    pack.StacksForScriptRemoval(kRemovalSword, Inventory::kAllOfIt, true) ==
    std::vector<Inventory::Entry>{ NamedSword(1) });
  REQUIRE(
    pack.StacksForScriptRemoval(kRemovalSword, Inventory::kAllOfIt, false) ==
    std::vector<Inventory::Entry>{ inherited, NamedSword(1) });
}

TEST_CASE("A script removal of all takes two full stacks without wrapping",
          "[Inventory][Thornswood8390][Thornswood8355]")
{
  constexpr auto kMost = std::numeric_limits<uint32_t>::max();
  Inventory pack;
  pack.entries = { { kRemovalSword, kMost }, NamedSword(kMost) };
  const auto taken =
    pack.StacksForScriptRemoval(kRemovalSword, Inventory::kAllOfIt, false);
  REQUIRE(taken == pack.entries);
  pack.RemoveItems(taken);
  REQUIRE(pack.IsEmpty());
}
