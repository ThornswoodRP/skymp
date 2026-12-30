#include "ScriptAddedForms.h"
#include "LeveledListUtils.h"
#include "WorldState.h"
#include "libespm/Loader.h"
#include "script_classes/PapyrusFormList.h"
#include <catch2/catch_all.hpp>

extern espm::Loader& GetEspmLoader();

// Thornswood #10115: what scripts add with AddForm is drawn from with the
// lists' own entries.

TEST_CASE("ScriptAddedForms keeps form list additions newest first",
          "[ScriptAddedForms]")
{
  ScriptAddedForms added;
  REQUIRE(added.GetFormList(1) == nullptr);

  REQUIRE(added.AddToFormList(1, 10));
  REQUIRE(added.AddToFormList(1, 20));
  REQUIRE_FALSE(added.AddToFormList(1, 10));
  REQUIRE(*added.GetFormList(1) == std::vector<uint32_t>{ 20, 10 });

  REQUIRE_FALSE(added.RemoveFromFormList(1, 30));
  REQUIRE(added.RemoveFromFormList(1, 20));
  REQUIRE(*added.GetFormList(1) == std::vector<uint32_t>{ 10 });

  added.RevertFormList(1);
  REQUIRE(added.GetFormList(1) == nullptr);
}

TEST_CASE("ScriptAddedForms keeps leveled list additions until Revert",
          "[ScriptAddedForms]")
{
  ScriptAddedForms added;
  added.AddToLeveledList(1, { 10, 1, 2 });
  added.AddToLeveledList(1, { 10, 5, 1 });
  REQUIRE(added.GetLeveledList(1)->size() == 2);
  REQUIRE(added.GetLeveledList(2) == nullptr);

  added.RevertLeveledList(1);
  REQUIRE(added.GetLeveledList(1) == nullptr);

  added.AddToFormList(3, 30);
  added.AddToLeveledList(4, { 40, 1, 1 });
  added.Clear();
  REQUIRE(added.GetFormList(3) == nullptr);
  REQUIRE(added.GetLeveledList(4) == nullptr);
}

TEST_CASE("Removing a created reference affects only its memberships",
          "[ScriptAddedForms]")
{
  ScriptAddedForms added;
  constexpr uint32_t first = 0xff000001, second = 0xff000002;
  added.AddToFormList(1, first);
  added.AddToFormList(1, second);
  added.AddToFormList(2, first);
  added.AddToFormList(3, first);
  added.RevertFormList(3);
  added.AddToFormList(3, 10);
  added.ForgetReference(first);
  REQUIRE(added.GetFormList(1));
  CHECK(*added.GetFormList(1) == std::vector<uint32_t>{ second });
  CHECK_FALSE(added.GetFormList(2));
  REQUIRE(added.GetFormList(3));
  CHECK(*added.GetFormList(3) == std::vector<uint32_t>{ 10 });
  added.ForgetReference(second);
  CHECK_FALSE(added.GetFormList(1));
}

TEST_CASE("EvaluateList draws from what scripts added", "[espm]")
{
  const uint32_t LItemFoodCabbage75 = 0x10bf6a;
  const uint32_t FoodCabbage = 0x64b3f;
  const uint32_t Gold001 = 0xf;
  auto& br = GetEspmLoader().GetBrowser();
  auto leveledList = br.LookupById(LItemFoodCabbage75);

  ScriptAddedForms added;
  added.AddToLeveledList(LItemFoodCabbage75, { Gold001, 1, 3 });
  // Above the level asked for, so never drawn
  added.AddToLeveledList(LItemFoodCabbage75, { 0x1, 99, 1 });

  uint8_t chanceNone = 0;
  int cabbages = 0, golds = 0;
  for (int i = 0; i < 1000; ++i) {
    auto res =
      LeveledListUtils::EvaluateList(br, leveledList, 10, &chanceNone, &added);
    REQUIRE(res.size() == 1);
    if (res[0].formId == FoodCabbage) {
      REQUIRE(res[0].count == 1);
      ++cabbages;
    } else {
      REQUIRE(res[0].formId == Gold001);
      REQUIRE(res[0].count == 3);
      ++golds;
    }
  }
  REQUIRE(cabbages > 0);
  REQUIRE(golds > 0);

  // Without the additions, only the record's own entry
  for (int i = 0; i < 100; ++i) {
    auto res =
      LeveledListUtils::EvaluateList(br, leveledList, 10, &chanceNone);
    REQUIRE(res.size() == 1);
    REQUIRE(res[0].formId == FoodCabbage);
  }
}

TEST_CASE("FormList forms put what scripts added first", "[espm]")
{
  auto& br = GetEspmLoader().GetBrowser();
  auto record = br.LookupById(0x21e81);

  WorldState worldState;
  REQUIRE(PapyrusFormList::GetForms(record, &worldState) ==
          std::vector<uint32_t>{ 0x4e4bb, 0x3eab9 });

  worldState.scriptAddedForms.AddToFormList(0x21e81, 0xf);
  REQUIRE(PapyrusFormList::GetForms(record, &worldState) ==
          std::vector<uint32_t>{ 0xf, 0x4e4bb, 0x3eab9 });
  REQUIRE(PapyrusFormList::GetForms(record, nullptr) ==
          std::vector<uint32_t>{ 0x4e4bb, 0x3eab9 });

  worldState.Clear();
  REQUIRE(PapyrusFormList::GetForms(record, &worldState).size() == 2);
}
