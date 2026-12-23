#include "LeveledListUtils.h"
#include "libespm/Loader.h"
#include "libespm/espm.h"
#include <algorithm>
#include <atomic>
#include <catch2/catch_all.hpp>
#include <memory>
#include <numeric>
#include <spdlog/spdlog.h>
#include <thread>

extern espm::Loader& GetEspmLoader();

using namespace std::chrono_literals;

TEST_CASE("Bug", "[espm]")
{
  espm::CompressedFieldsCache dummyCache;

  auto chestId = 0x774bf;

  // THORNSWOOD (Thornswood #9080's engine build): the watchdog is detached,
  // so it outlives this test. It held `finished` by reference to this
  // frame, and once the test returned it read whatever later tests left
  // there: a false read kept it waiting, and 10 s after this test began it
  // aborted whichever test was running then (skymp #369's build aborted
  // the Jorrvaskr movement test that way). It owns its flag now.
  auto finished = std::make_shared<std::atomic<bool>>(false);

  std::thread([finished] {
    auto was = std::chrono::system_clock::now();

    while (finished->load() == false) {
      std::this_thread::sleep_for(1ms);

      auto now = std::chrono::system_clock::now();
      if (now - was > 10s) {
        printf(
          "EvaluateListRecurse didn't finish for a single container after 10s "
          "of waiting. Consider it's an infinite loop\n");
        std::abort();
      }
    }
  }).detach();

  auto chest = espm::Convert<espm::CONT>(
    GetEspmLoader().GetBrowser().LookupById(chestId).rec);
  auto objects = chest->GetData(dummyCache).objects;
  std::vector<espm::LookupResult> leveled;
  for (auto obj : objects) {
    leveled.push_back(GetEspmLoader().GetBrowser().LookupById(obj.formId));
  }

  for (auto lvli : leveled) {
    for (int i = 0; i < 100; ++i) {
      const int pcLevel = 1, count = 1;
      auto result = LeveledListUtils::EvaluateListRecurse(
        GetEspmLoader().GetBrowser(), lvli, count, pcLevel, nullptr);
    }
  }
  finished->store(true);
}

TEST_CASE("Evaluate LItemFoodCabbage75", "[espm]")
{
  auto LItemFoodCabbage75 = 0x10bf6a;
  auto FoodCabbage = 0x64b3f;
  auto& br = GetEspmLoader().GetBrowser();
  auto leveledList = br.LookupById(LItemFoodCabbage75);

  int totalItems = 0;

  for (int i = 0; i < 100000; ++i) {
    auto res = LeveledListUtils::EvaluateList(br, leveledList);
    if (res.size() > 0) {
      REQUIRE(res.size() == 1);
      REQUIRE(res[0].formId == FoodCabbage);
      REQUIRE(res[0].count == 1);
      totalItems += res[0].count;
    }
  }

  REQUIRE(totalItems > 74000);
  REQUIRE(totalItems < 76000);
}

TEST_CASE("Evaluate recurse LItemFoodCabbage", "[espm]")
{
  auto LItemFoodCabbage = 0x10bf6e;
  auto FoodCabbage = 0x64b3f;
  auto& br = GetEspmLoader().GetBrowser();
  auto leveledList = br.LookupById(LItemFoodCabbage);

  for (int i = 0; i < 100; i++) {
    auto res = LeveledListUtils::EvaluateListRecurse(br, leveledList);
    REQUIRE(res.size() == 1);
    REQUIRE(res[FoodCabbage] >= 1);
    REQUIRE(res[FoodCabbage] <= 5);
  }

  // "Calculate for each" flag is not set
  auto r = LeveledListUtils::EvaluateListRecurse(br, leveledList, 10);
  REQUIRE(r.size() == 1);
  REQUIRE(r[FoodCabbage] % 10 == 0);
}

TEST_CASE("Evaluate LootGoldChange25", "[espm]")
{
  auto LootGoldChange25 = 0x4f78d;
  auto Gold001 = 0xf;
  auto& br = GetEspmLoader().GetBrowser();
  auto leveledList = br.LookupById(LootGoldChange25);

  int n[10] = { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 };

  for (int i = 0; i < 100000; ++i) {
    auto res = LeveledListUtils::EvaluateList(br, leveledList);
    if (res.size() == 0) {
      n[0]++;
    }
    if (res.size() > 0) {
      REQUIRE(res.size() == 1);
      REQUIRE(res[0].formId == Gold001);
      n[res[0].count]++;
    }
  }

  int initial_sum = 0;

  REQUIRE(std::accumulate(n, n + 10, initial_sum) == 100000);
  REQUIRE(abs(std::accumulate(n + 1, n + 10, initial_sum) / 9 - n[1]) <
          300); // difference between n[1] and avg(1..9) should be < 300
}

TEST_CASE("Evaluate DeathItemDraugr", "[espm]")
{
  auto DeathItemDraugr = 0x3ad7f;
  auto& br = GetEspmLoader().GetBrowser();
  auto leveledList = br.LookupById(DeathItemDraugr);

  auto res = LeveledListUtils::EvaluateList(br, leveledList);
  REQUIRE(res.size() == 5);
}

TEST_CASE("Evaluate LItemWeaponDaggerTown", "[espm]")
{
  auto LItemWeaponDaggerTown = 0x17177;
  auto& br = GetEspmLoader().GetBrowser();
  auto leveledList = br.LookupById(LItemWeaponDaggerTown);

  // Normally this leveled list returns one of daggers (iron, steel, etc)
  auto res = LeveledListUtils::EvaluateListRecurse(br, leveledList, 1);
  REQUIRE(res.size() == 1);

  // But if we increase count, we will get a lot of different daggers
  // The reason is "Each" flag is set
  res = LeveledListUtils::EvaluateListRecurse(br, leveledList, 1000);

  REQUIRE(res.size() == 5);
  REQUIRE(res[0x1397e] > 100);
  REQUIRE(res[0x13986] > 100);
  REQUIRE(res[0x1398e] > 30);
  REQUIRE(res[0x13996] > 30);
  REQUIRE(res[0x1399e] > 30);

  // PlayerCharacter's level is 1. Only IronDagger should be generated
  res = LeveledListUtils::EvaluateListRecurse(br, leveledList, 1000, 1);
  REQUIRE(res.size() == 1);
  REQUIRE(res[0x1397e] == 1000);
}

TEST_CASE("Evaluate LCharHorse", "[espm]")
{
  auto LCharHorse = 0x68d6f;
  auto& br = GetEspmLoader().GetBrowser();
  auto leveledList = br.LookupById(LCharHorse);

  std::map<uint32_t, uint32_t> results;

  for (int i = 0; i < 1000000; ++i) {
    auto res = LeveledListUtils::EvaluateListRecurse(br, leveledList, 1);
    REQUIRE(res.size() == 1);

    auto pair = *res.begin();
    results[pair.first] += pair.second;
    if (results.size() == 5) {
      break;
    }
  }

  REQUIRE(results.size() == 5);
  REQUIRE(results[0x68d6e] > 0);
  REQUIRE(results[0x68d6d] > 0);
  REQUIRE(results[0x68d6b] > 0);
  REQUIRE(results[0x68d5b] > 0);
  REQUIRE(results[0x68d07] > 0);
}

TEST_CASE("Evaluate LvlHorse template", "[espm]")
{
  auto LvlHorse = 0x68d71;
  auto& br = GetEspmLoader().GetBrowser();
  auto horse = br.LookupById(LvlHorse);

  std::map<uint32_t, uint32_t> results;

  for (int i = 0; i < 1000000; ++i) {
    auto res = LeveledListUtils::EvaluateTemplateChain(br, horse, 1);
    REQUIRE(res.size() == 2);
    REQUIRE(res[0] == LvlHorse);

    results[res[1]] += 1;
    if (results.size() == 5) {
      break;
    }
  }

  REQUIRE(results.size() == 5);
  REQUIRE(results[0x68d6e] > 0);
  REQUIRE(results[0x68d6d] > 0);
  REQUIRE(results[0x68d6b] > 0);
  REQUIRE(results[0x68d5b] > 0);
  REQUIRE(results[0x68d07] > 0);
}

TEST_CASE("Evaluate LvlMudcrab template", "[espm]")
{
  auto LvlMudcrab = 0x8cacc;
  auto& br = GetEspmLoader().GetBrowser();
  auto mudcrab = br.LookupById(LvlMudcrab);

  std::map<uint32_t, uint32_t> countByFormId;

  for (int i = 0; i < 100'000; i++) {
    constexpr int kPcLevel = 5;
    auto chain =
      LeveledListUtils::EvaluateTemplateChain(br, mudcrab, kPcLevel);
    REQUIRE(chain.size() == 2);
    REQUIRE(chain[0] == 0x8cacc);
    ++countByFormId[chain[1]];
  }

  // formId e4010 level 1
  // formId e4010 level 1
  // formId e4011 level 1
  // formId e4011 level 5
  // So with level 5 should be 50/50

  REQUIRE(countByFormId.size() == 2);

  int64_t countA = static_cast<int64_t>(countByFormId.begin()->second);
  int64_t countB = static_cast<int64_t>((--countByFormId.end())->second);

  // usually diff is less than 100, but we don't want to fail tests randomly
  REQUIRE(std::abs(countA - countB) < 2000);
}

// THORNSWOOD (Thornswood #9465). A chain an actor saved is kept only while it
// is one its base makes. Halldir's Cairn's wizard ghost b28a5 has the
// template b289e, whose template is the list LCharGhostWizard 104b62; the
// list drew encGhost04Magic 104b5e, which goes on to 39d4a and 39cf4.
TEST_CASE("TemplateChainHolds keeps only a chain its base makes", "[espm]")
{
  auto& br = GetEspmLoader().GetBrowser();

  const std::vector<uint32_t> halldir = { 0xb28a5, 0xb289e, 0x104b5e, 0x39d4a,
                                          0x39cf4 };
  REQUIRE(LeveledListUtils::TemplateChainHolds(br, 0xb28a5, halldir));

  // Another base: the chain a placed actor kept after a plugin moved its
  // base to the list's pick is not one the new base makes, and back again.
  REQUIRE_FALSE(LeveledListUtils::TemplateChainHolds(br, 0x104b5e, halldir));
  const std::vector<uint32_t> pick = { 0x104b5e, 0x39d4a, 0x39cf4 };
  REQUIRE(LeveledListUtils::TemplateChainHolds(br, 0x104b5e, pick));
  REQUIRE_FALSE(LeveledListUtils::TemplateChainHolds(br, 0xb28a5, pick));

  // The list cannot draw an NPC that is not on it.
  const std::vector<uint32_t> wrongDraw = { 0xb28a5, 0xb289e, 0x39d4a,
                                            0x39cf4 };
  REQUIRE_FALSE(LeveledListUtils::TemplateChainHolds(br, 0xb28a5, wrongDraw));

  // A chain that stops before its last NPC's template is not whole.
  const std::vector<uint32_t> cut = { 0xb28a5, 0xb289e };
  REQUIRE_FALSE(LeveledListUtils::TemplateChainHolds(br, 0xb28a5, cut));
  const std::vector<uint32_t> headOnly = { 0xb28a5 };
  REQUIRE_FALSE(LeveledListUtils::TemplateChainHolds(br, 0xb28a5, headOnly));

  REQUIRE_FALSE(LeveledListUtils::TemplateChainHolds(br, 0xb28a5, {}));
}

TEST_CASE("TemplateChainHolds holds every chain EvaluateTemplateChain makes",
          "[espm]")
{
  auto& br = GetEspmLoader().GetBrowser();
  for (uint32_t head : { 0xb28a5u, 0x68d71u, 0x8caccu, 0x39cf4u }) {
    const auto lookup = br.LookupById(head);
    for (int i = 0; i < 200; ++i) {
      const auto chain =
        LeveledListUtils::EvaluateTemplateChain(br, lookup, 1);
      REQUIRE(LeveledListUtils::TemplateChainHolds(br, head, chain));
    }
  }
}
