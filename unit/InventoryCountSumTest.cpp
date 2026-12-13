#include "Inventory.h"
#include <catch2/catch_all.hpp>
#include <cstdint>
#include <limits>
#include <nlohmann/json.hpp>

// Thornswood #8355. A pack can hold several stacks of one item: AddItems
// keeps apart stacks that differ in anything but their count (a name, a
// temper, a worn mark), and FromJson keeps every stack it reads. Each stack
// holds at most 4294967295, but GetItemCount and GetTotalItemCount added
// them into a uint32_t, so two full stacks of one item read 4294967294. The
// counts are now summed and answered in 64 bits.

namespace {
constexpr uint32_t kMost = std::numeric_limits<uint32_t>::max();
constexpr uint64_t kTwoFull = 2ull * kMost;
constexpr uint32_t kIronSword = 0x12eb7;
constexpr uint32_t kGold = 0xf;
}

TEST_CASE("Two full stacks of one item read as their sum",
          "[Inventory][Thornswood8355]")
{
  const auto entry =
    nlohmann::json{ { "baseId", kIronSword }, { "count", kMost } };
  const auto pack = Inventory::FromJson(
    nlohmann::json{ { "entries", nlohmann::json::array({ entry, entry }) } });
  REQUIRE(pack.entries.size() == 2);

  REQUIRE(pack.GetItemCount(kIronSword) == kTwoFull);
  REQUIRE(pack.GetTotalItemCount() == kTwoFull);
}

TEST_CASE("Stacks AddItems keeps apart read as their sum",
          "[Inventory][Thornswood8355]")
{
  Inventory::Entry named(kIronSword, kMost);
  named.name = "Old Sword";
  Inventory pack;
  pack.AddItems({ { kIronSword, kMost }, named, { kGold, 3 } });
  REQUIRE(pack.entries.size() == 3);

  REQUIRE(pack.GetItemCount(kIronSword) == kTwoFull);
  REQUIRE(pack.GetItemCount(kGold) == 3);
  REQUIRE(pack.GetTotalItemCount() == kTwoFull + 3);
}

TEST_CASE("A pack's count of many full stacks does not wrap",
          "[Inventory][Thornswood8355]")
{
  Inventory pack;
  constexpr uint32_t kStacks = 1000;
  for (uint32_t i = 0; i < kStacks; ++i) {
    pack.entries.push_back({ kGold, kMost });
  }
  REQUIRE(pack.GetItemCount(kGold) == uint64_t{ kStacks } * kMost);
  REQUIRE(pack.GetTotalItemCount() == uint64_t{ kStacks } * kMost);
}
