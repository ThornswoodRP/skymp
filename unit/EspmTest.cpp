#include "TestUtils.hpp"
#include "libespm/CELL.h"
#include "libespm/GroupUtils.h"
#include "libespm/IDLE.h"
#include "libespm/Loader.h"
#include "libespm/QUST.h"
#include "libespm/REFR.h"
#include <algorithm>
#include <catch2/catch_all.hpp>
#include <cctype>
#include <set>
#include <unordered_map>

extern espm::Loader& GetEspmLoader();

// These tests depend on the files shipped with Skyrim SE (pre-AE update).
// See README.md in project root for details.

TEST_CASE("Hash check", "[espm]")
{
  auto ci = getenv("CI");
  if (!ci || strcmp(ci, "true") != 0) {
    return spdlog::info("Skipping EspmTest Hash check - CI env not detected");
  }

  const auto hashes = GetEspmLoader().GetFilesInfo();
  for (const auto& [filename, info] : hashes) {
    DYNAMIC_SECTION(filename << " checksum and size test")
    {
      REQUIRE(espm::utils::GetCorrectHashcode(filename) == info.crc32);
    }
  }
}

TEST_CASE("Loads refr from Update.esm", "[espm]")
{
  auto& br = GetEspmLoader().GetBrowser();

  auto refr = br.LookupById(0x0100122a);
  REQUIRE(refr.rec);
  REQUIRE(refr.rec->GetType() == "REFR");
}

TEST_CASE("Loads Container", "[espm]")
{
  auto& br = GetEspmLoader().GetBrowser();
  espm::CompressedFieldsCache cache;

  auto barrel = br.LookupById(0x10cd5b);
  REQUIRE(barrel.rec->GetType() == "CONT");

  auto barrelData =
    reinterpret_cast<const espm::CONT*>(barrel.rec)->GetData(cache);

  REQUIRE(barrelData.editorId == std::string("BarrelFish01"));
  REQUIRE(barrelData.objects.size() == 2);
  REQUIRE(barrelData.objects[0].count == 1);
  REQUIRE(barrelData.objects[0].formId == 0x10d964);
  REQUIRE(barrelData.objects[1].count == 1);
  REQUIRE(barrelData.objects[1].formId == 0x10cd5e);
}

TEST_CASE("Loads Tree", "[espm]")
{
  auto& br = GetEspmLoader().GetBrowser();
  espm::CompressedFieldsCache cache;

  auto form = br.LookupById(0xbcf3d);
  REQUIRE(form.rec->GetType() == "TREE");

  auto data = reinterpret_cast<const espm::TREE*>(form.rec)->GetData(cache);
  REQUIRE(data.editorId == std::string("TreeFloraMountainFlower01Blue"));
  REQUIRE(data.resultItem == 0x77e1c);
  REQUIRE(data.useSound == 0x519d5);
}

TEST_CASE("Loads Flora", "[espm]")
{
  auto& br = GetEspmLoader().GetBrowser();
  espm::CompressedFieldsCache cache;

  auto form = br.LookupById(0x7e8c9);
  REQUIRE(form.rec->GetType() == "FLOR");

  auto data = reinterpret_cast<const espm::FLOR*>(form.rec)->GetData(cache);
  REQUIRE(data.editorId == std::string("BirdsNest"));
  REQUIRE(data.resultItem == 0x7e8c8);
  REQUIRE(data.useSound == 0x100f88);
}

TEST_CASE("Loads LeveledItem", "[espm]")
{
  auto& br = GetEspmLoader().GetBrowser();
  espm::CompressedFieldsCache cache;

  auto form = br.LookupById(0x10e992);
  REQUIRE(form.rec->GetType() == "LVLI");

  auto data = reinterpret_cast<const espm::LVLI*>(form.rec)->GetData(cache);
  REQUIRE(data.editorId == std::string("lItemGems10"));
  REQUIRE(data.leveledItemFlags == (espm::LVLI::AllLevels | espm::LVLI::Each));
  REQUIRE((int)data.numEntries == 48);
  REQUIRE(data.entries[0].count == 1);
  REQUIRE(data.entries[0].level == 1);
  REQUIRE(data.entries[0].formId == 0x63b45);
  REQUIRE(data.entries[47].count == 1);
  REQUIRE(data.entries[47].level == 46);
  REQUIRE(data.entries[47].formId == 0x6851f);
  REQUIRE(data.chanceNone == 90);
}

TEST_CASE("Loads Conditions", "[espm]")
{
  auto& br = GetEspmLoader().GetBrowser();
  espm::CompressedFieldsCache cache;

  auto form = br.LookupById(0x200E8F4);
  REQUIRE(form.rec->GetType() == "COBJ");

  auto data = reinterpret_cast<const espm::COBJ*>(form.rec)->GetData(cache);
  REQUIRE(form.rec->GetEditorId(cache) ==
          std::string("DLC1TemperArmorVampireCuirassRoyalRed"));
  REQUIRE(data.conditions.size() == 2);

  REQUIRE(data.conditions[0].GetOperator() ==
          espm::CTDA::Operator::NotEqualTo);
  REQUIRE(data.conditions[0].GetFlags() == espm::CTDA::Flags::OR);
  REQUIRE(data.conditions[0].functionIndex ==
          659); // EPTemperingItemIsEnchanted
  REQUIRE(data.conditions[0].comparisonValue == 1);
  REQUIRE(data.conditions[0].runOnType == espm::CTDA::RunOnTypeFlags::Subject);
  REQUIRE(data.conditions[0].reference == 0);
  REQUIRE(data.conditions[0].GetDefaultData().firstParameter == 0);
  REQUIRE(data.conditions[0].GetDefaultData().secondParameter == 0);

  REQUIRE(data.conditions[1].GetOperator() == espm::CTDA::Operator::EqualTo);
  REQUIRE(data.conditions[1].GetFlags() == espm::CTDA::Flags::ANDORDEFAULT);
  REQUIRE(data.conditions[1].functionIndex == 448); // HasPerk
  REQUIRE(data.conditions[1].comparisonValue == 1);
  REQUIRE(data.conditions[1].runOnType == espm::CTDA::RunOnTypeFlags::Subject);
  REQUIRE(data.conditions[1].reference == 0);
  REQUIRE(data.conditions[1].GetDefaultData().firstParameter ==
          0x5218E); // ArcaneBlacksmith
  REQUIRE(data.conditions[1].GetDefaultData().secondParameter == 0);
}

TEST_CASE("Loads factions", "[espm]")
{
  auto& br = GetEspmLoader().GetBrowser();
  espm::CompressedFieldsCache cache;

  auto form = br.LookupById(0x00EB091);
  REQUIRE(form.rec->GetType() == "FACT");
  auto data = reinterpret_cast<const espm::FACT*>(form.rec)->GetData(cache);
  REQUIRE(form.rec->GetEditorId(cache) ==
          std::string("KhajiitCaravanFaction"));

  REQUIRE(static_cast<uint32_t>(data.flags) ==
          static_cast<uint32_t>(espm::FACT::Flags::CanBeOwner));

  REQUIRE(data.interfactionRelations.size() == 2);
  REQUIRE(data.interfactionRelations[0].factionFormId == 275865);
  REQUIRE(data.interfactionRelations[0].unusedMod == 0);
  REQUIRE(data.interfactionRelations[0].combat ==
          espm::FACT::CombatState::Friend);
  REQUIRE(data.interfactionRelations[1].factionFormId == 113856);
  REQUIRE(data.interfactionRelations[1].unusedMod == 0);
  REQUIRE(data.interfactionRelations[1].combat ==
          espm::FACT::CombatState::Friend);

  REQUIRE(data.crimeGold.arrest == 1);
  REQUIRE(data.crimeGold.attackOnSight == 1);
}

TEST_CASE("Loads script-related subrecords for SovngardeWatcherStatue2",
          "[espm]")
{
  auto& br = GetEspmLoader().GetBrowser();
  espm::CompressedFieldsCache cache;
  auto form = br.LookupById(0x105d05);
  REQUIRE(form.rec->GetType() == "ACTI");

  auto data = reinterpret_cast<const espm::ACTI*>(form.rec)->GetData(cache);
  REQUIRE(data.scriptData.version == 5);
  REQUIRE(data.scriptData.objFormat == 2);
  REQUIRE(data.scriptData.scripts.size() == 1);
  REQUIRE(data.scriptData.scripts.front().scriptName ==
          "sovngardestatuescript");
  REQUIRE(data.scriptData.scripts.front().properties.size() == 1);
  REQUIRE(data.scriptData.scripts.front().properties.begin()->name == "MQ305");
  REQUIRE(data.scriptData.scripts.front().properties.begin()->type ==
          espm::Property::Type::Object);
  REQUIRE(data.scriptData.scripts.front().properties.begin()->status == 1);
  REQUIRE(data.scriptData.scripts.front().properties.begin()->value.formId ==
          0x46ef2);
}

TEST_CASE("Loads script-related subrecords for BearTrap01", "[espm]")
{
  auto& br = GetEspmLoader().GetBrowser();
  espm::CompressedFieldsCache cache;
  auto form = br.LookupById(0x7144d);
  REQUIRE(form.rec->GetType() == "ACTI");

  auto data = reinterpret_cast<const espm::ACTI*>(form.rec)->GetData(cache);
  REQUIRE(data.scriptData.version == 5);
  REQUIRE(data.scriptData.objFormat == 2);

  REQUIRE(data.scriptData.scripts.size() == 2);

  REQUIRE(data.scriptData.scripts[0].scriptName == "TrapBear");
  REQUIRE(data.scriptData.scripts[0].properties ==
          std::set<espm::Property>{
            espm::Property::Object("LightFoot", 0x5820c),
            espm::Property::Object("LightFootTriggerPercent", 0x67194),
            espm::Property::Int("LvlDamage1", 20),
            espm::Property::Int("LvlDamage2", 25),
            espm::Property::Int("LvlDamage3", 30),
            espm::Property::Int("LvlDamage4", 35),
            espm::Property::Int("LvlDamage5", 40),
            espm::Property::Int("LvlDamage6", 45),
            espm::Property::Int("LvlThreshold1", 6),
            espm::Property::Int("LvlThreshold2", 10),
            espm::Property::Int("LvlThreshold3", 14),
            espm::Property::Int("LvlThreshold4", 18),
            espm::Property::Int("LvlThreshold5", 22) });

  REQUIRE(data.scriptData.scripts[1].scriptName == "TrapHitBase");
  REQUIRE(data.scriptData.scripts[1].properties ==
          std::set<espm::Property>{
            espm::Property::Bool("canDisease", true),
            espm::Property::Object("GhostAbility", 0x5030b),
            espm::Property::Bool("hitOnlyOnce", true),
            espm::Property::Bool("rumble", true),
            espm::Property::Float("rumbleAmount", 0.2f),
            espm::Property::Float("rumbleDuration", 0.5f),
            espm::Property::Float("staggerAmount", 0.5f),
            espm::Property::Bool("trapCausesStagger", true),
            espm::Property::Object("TrapDiseaseAtaxia", 0x10a24a),
            espm::Property::Object("TrapDiseaseBoneBreakFever", 0x10a24c),
            espm::Property::Object("TrapDiseaseBrainRot", 0x10a24d),
            espm::Property::Object("TrapDiseaseRattles", 0x10a24e),
            espm::Property::Object("TrapDiseaseRockjoint", 0x10a24f),
            espm::Property::Object("TrapDiseaseWitbane", 0x10a250) });
}

TEST_CASE("Loads FormList", "[espm]")
{
  auto& br = GetEspmLoader().GetBrowser();
  espm::CompressedFieldsCache cache;

  auto form = br.LookupById(0x21e81);
  REQUIRE(form.rec->GetType() == "FLST");

  auto data = reinterpret_cast<const espm::FLST*>(form.rec)->GetData(cache);
  REQUIRE(data.formIds == std::vector<uint32_t>({ 0x4e4bb, 0x3eab9 }));
}

TEST_CASE("Loads refr with primitive", "[espm]")
{
  auto& br = GetEspmLoader().GetBrowser();
  espm::CompressedFieldsCache cache;

  auto refr = br.LookupById(0xc07f0);
  REQUIRE(refr.rec);
  REQUIRE(refr.rec->GetType() == "REFR");

  auto data = reinterpret_cast<const espm::REFR*>(refr.rec)->GetData(cache);
  REQUIRE(abs(data.boundsDiv2[0] - 334.1504f) < 0.1);
  REQUIRE(abs(data.boundsDiv2[1] - 262.88865f) < 0.1);
  REQUIRE(abs(data.boundsDiv2[2] - 221.2002f) < 0.1);
}

TEST_CASE("Loads ConstructibleObject", "[espm]")
{
  enum
  {
    CraftingSmithingForge = 0x00088105
  };

  auto& br = GetEspmLoader().GetBrowser();
  espm::CompressedFieldsCache cache;

  auto form = br.LookupById(0xdb89e);
  REQUIRE(form.rec->GetType() == "COBJ");

  auto data = reinterpret_cast<const espm::COBJ*>(form.rec)->GetData(cache);
  REQUIRE(data.benchKeywordId == CraftingSmithingForge);
  REQUIRE(data.outputObjectFormId == 0x1398a);
  REQUIRE(data.outputCount == 1);

  REQUIRE(data.inputObjects.size() == 3);
  REQUIRE(data.inputObjects[0].formId == 0x5ace4);
  REQUIRE(data.inputObjects[0].count == 1);
  REQUIRE(data.inputObjects[1].formId == 0x800e4);
  REQUIRE(data.inputObjects[1].count == 3);
  REQUIRE(data.inputObjects[2].formId == 0x5ace5);
  REQUIRE(data.inputObjects[2].count == 4);
}

TEST_CASE("Loads Furniture", "[espm]")
{
  auto& br = GetEspmLoader().GetBrowser();
  espm::CompressedFieldsCache cache;

  auto form = br.LookupById(0xbbcf1);

  REQUIRE(form.rec->GetType() == "FURN");

  auto keywordIds = form.rec->GetKeywordIds(cache);
  std::set<std::string> keywords;
  for (auto id : keywordIds) {
    keywords.insert(br.LookupById(id).rec->GetEditorId(cache));
  }
  REQUIRE(keywords ==
          std::set<std::string>(
            { "CraftingSmithingForge", "CraftingSmithingSkyforge",
              "FurnitureForce3rdPerson", "FurnitureSpecial",
              "isBlacksmithForge", "RaceToScale", "WICraftingSmithing" }));
}

TEST_CASE("Loads Outfit", "[espm]")
{
  auto& br = GetEspmLoader().GetBrowser();
  espm::CompressedFieldsCache cache;

  auto form = br.LookupById(0x10fe82);
  REQUIRE(form.rec);
  REQUIRE(form.rec->GetType() == espm::OTFT::kType);

  auto outfit = espm::Convert<espm::OTFT>(form.rec);
  REQUIRE(outfit->GetData(cache).count == 2);
  REQUIRE(outfit->GetData(cache).formIds[0] == 0xabf4a);
  REQUIRE(outfit->GetData(cache).formIds[1] == 0x10fe83);
}

TEST_CASE("Loads Npc", "[espm]")
{
  auto& br = GetEspmLoader().GetBrowser();
  espm::CompressedFieldsCache cache;

  auto form = br.LookupById(0x7);
  REQUIRE(form.rec);
  REQUIRE(form.rec->GetType() == espm::NPC_::kType);

  auto npc = espm::Convert<espm::NPC_>(form.rec);

  espm::CompressedFieldsCache compressedFieldsCache;
  REQUIRE(npc->GetData(compressedFieldsCache).defaultOutfitId == 0x1697c);
  REQUIRE(npc->GetData(compressedFieldsCache).sleepOutfitId == 0x0);
  REQUIRE(npc->GetData(compressedFieldsCache).objects.size() == 16);
  REQUIRE(npc->GetData(compressedFieldsCache).templateDataFlags == 0);
}

TEST_CASE("Loads Weapon", "[espm]")
{
  auto& br = GetEspmLoader().GetBrowser();
  espm::CompressedFieldsCache cache;

  auto form = br.LookupById(0x12eb7);
  REQUIRE(form.rec);
  REQUIRE(form.rec->GetType() == espm::WEAP::kType);

  auto npc = espm::Convert<espm::WEAP>(form.rec);

  REQUIRE(npc->GetData(cache).weapData);
  REQUIRE(npc->GetData(cache).weapData->damage == 7);
  REQUIRE(npc->GetData(cache).weapData->value == 25);
  REQUIRE(npc->GetData(cache).weapData->weight == 9.f);
}

TEST_CASE("A key is an item, with its weight", "[espm]")
{
  // Thornswood #7171. KEYM RiftenConfiscatedGoodsChestKey; Skyrim's keys
  // weigh nothing.
  auto& br = GetEspmLoader().GetBrowser();
  espm::CompressedFieldsCache cache;

  auto form = br.LookupById(0x10e7e6);
  REQUIRE(form.rec);
  REQUIRE(form.rec->GetType() == espm::KEYM::kType);
  REQUIRE(espm::utils::IsItem(form.rec->GetType()));
  auto key = espm::Convert<espm::KEYM>(form.rec);
  REQUIRE(key);
  REQUIRE(key->GetData(cache).weight == 0.f);
}

TEST_CASE("Loads NPC factions", "[espm]")
{
  enum
  {
    GuardWhiterunImperialGuardhouseSleep = 0x1000ef
  };

  auto& br = GetEspmLoader().GetBrowser();

  auto form = br.LookupById(GuardWhiterunImperialGuardhouseSleep);
  REQUIRE(form.rec);
  REQUIRE(form.rec->GetType() == espm::NPC_::kType);

  auto npc = espm::Convert<espm::NPC_>(form.rec);

  espm::CompressedFieldsCache compressedFieldsCache;
  REQUIRE(npc->GetData(compressedFieldsCache).factions.size() == 8);
  REQUIRE(npc->GetData(compressedFieldsCache).factions[0].formId == 0x28848);
  REQUIRE(npc->GetData(compressedFieldsCache).factions[0].rank == 0);
}

TEST_CASE("Loads NPC flags", "[espm]")
{
  enum
  {
    MQ304Kodlak = 0x9700e
  };

  auto& br = GetEspmLoader().GetBrowser();

  auto form = br.LookupById(MQ304Kodlak);
  REQUIRE(form.rec);
  REQUIRE(form.rec->GetType() == espm::NPC_::kType);

  auto npc = espm::Convert<espm::NPC_>(form.rec);

  espm::CompressedFieldsCache compressedFieldsCache;
  REQUIRE(npc->GetData(compressedFieldsCache).isEssential == true);
  REQUIRE(npc->GetData(compressedFieldsCache).isProtected == false);
}

TEST_CASE("Loads script names", "[espm]")
{
  auto& br = GetEspmLoader().GetBrowser();
  espm::CompressedFieldsCache cache;
  auto res = br.LookupById(788464);

  REQUIRE(res.rec);
  espm::ScriptData scr;
  res.rec->GetScriptData(&scr, cache);

  REQUIRE(scr.scripts.size() == 1);
  REQUIRE(scr.scripts[0].scriptName == "defaultsetStageTrigSCRIPT");
}

TEST_CASE("Correctly parses tree structure", "[espm]")
{
  auto& br = GetEspmLoader().GetBrowser();

  auto form = br.LookupById(0xc07f0);
  REQUIRE(form.rec);

  std::vector<std::string> parentGroupTypeLabels;
  for (const auto groupPtr : br.GetParentGroupsEnsured(form.rec)) {
    parentGroupTypeLabels.emplace_back(
      espm::utils::ToString(groupPtr->GetGroupType()) + ":" +
      std::to_string(groupPtr->GetGroupLabelAsUint()));
  }
  REQUIRE(parentGroupTypeLabels ==
          std::vector<std::string>{
            "TOP:1145852503", // WRLD
            "WORLD_CHILDREN:107119",
            "CELL_CHILDREN:107120",
            "CELL_PERSISTENT_CHILDREN:107120",
          });

  const auto root = br.GetParentGroupsEnsured(form.rec)[0];
  REQUIRE(root);
  std::vector<uint32_t> records;
  espm::ForEachChildRecord(br, root,
                           [&records](const espm::RecordHeader* rec) {
                             records.emplace_back(rec->GetId());
                             return false;
                           });
  REQUIRE(records ==
          std::vector<uint32_t>{
            0x3c,    0x1691d, 0x16bb4, 0x16d71, 0x1a26f, 0x1b44a, 0x1cdd3,
            0x1cdd9, 0x1e49d, 0x1ee62, 0x1fae2, 0x204c7, 0x20bfe, 0x20dcb,
            0x21edb, 0x243de, 0x278dd, 0x29ab7, 0x2a9d8, 0x2b101, 0x2c965,
            0x2ee41, 0x34240, 0x35699, 0x37edf, 0x3a9d6, 0x419e1, 0x46033,
            0x4f838, 0x50015, 0x69857, 0x6ed38, 0x94b35, 0xc350d, 0xc97eb,
            0xd45f0, 0x104217 });
}

TEST_CASE("Parsing RACE", "[espm]")
{
  auto& br = GetEspmLoader().GetBrowser();

  // Ri'saad is a Khajiit roving merchant from caravan.
  const uint32_t kRisaadFormId = 0x0001B1DB;

  auto form = br.LookupById(kRisaadFormId);

  REQUIRE(form.rec->GetType() == "NPC_");

  espm::CompressedFieldsCache compressedFieldsCache;

  auto npc = espm::Convert<espm::NPC_>(form.rec);
  uint32_t raceId = npc->GetData(compressedFieldsCache).race;
  auto raceInfo = GetEspmLoader().GetBrowser().LookupById(raceId);

  REQUIRE(raceInfo.rec->GetType() == "RACE");
}

namespace {
class MyEspmProvider
{
public:
  espm::Loader& GetEspm() { return GetEspmLoader(); }

  espm::CompressedFieldsCache& GetEspmCache()
  {
    return compressedFieldsCache;
  };

private:
  espm::CompressedFieldsCache compressedFieldsCache;
};
}

TEST_CASE("espm::GetData wrapper is able to get record data", "[espm]")
{
  MyEspmProvider provider;

  constexpr uint32_t kArgonianRace = 0x00013740;
  constexpr uint32_t kIronSword = 0x00012eb7;

  REQUIRE_THROWS_WITH(espm::GetData<espm::RACE>(
                        0xDEADBEEF, static_cast<MyEspmProvider*>(nullptr)),
                      Catch::Matchers::ContainsSubstring(
                        "Unable to find record without EspmProvider"));

  REQUIRE_THROWS_WITH(
    espm::GetData<espm::RACE>(0xDEADBEEF, &provider),
    Catch::Matchers::ContainsSubstring("Record 0xdeadbeef doesn't exist"));

  REQUIRE_THROWS_WITH(espm::GetData<espm::RACE>(kIronSword, &provider),
                      Catch::Matchers::ContainsSubstring(
                        "Expected record 0x12eb7 to be RACE, but found WEAP"));

  // Verify that data wasn't default constructed
  auto data = espm::GetData<espm::RACE>(kArgonianRace, &provider);
  REQUIRE(abs(data.healRegen - 0.7f) < std::numeric_limits<float>::epsilon());
}

TEST_CASE("GMST parsing", "[espm]")
{
  MyEspmProvider provider;
  REQUIRE(
    espm::GetData<espm::GMST>(espm::GMST::kFMaxArmorRating, &provider).value ==
    80);
}

TEST_CASE("ARMO parsing", "[espm]")
{
  MyEspmProvider provider;
  {
    // Iron Gauntlets
    auto data = espm::GetData<espm::ARMO>(0x12e46, &provider);
    REQUIRE(data.baseRatingX100 == 1000);
    REQUIRE(data.baseValue == 25);
    REQUIRE(data.weight == 5);
  }
  {
    // Iron Boots
    auto data = espm::GetData<espm::ARMO>(0x12e4b, &provider);
    REQUIRE(data.baseRatingX100 == 1000);
    REQUIRE(data.baseValue == 25);
    REQUIRE(data.weight == 6);
  }
  {
    // Iron Boots
    auto data = espm::GetData<espm::ARMO>(0x12e4d, &provider);
    REQUIRE(data.baseRatingX100 == 1500);
    REQUIRE(data.baseValue == 60);
    REQUIRE(data.weight == 5);
  }
  {
    // Hide Boots
    auto data = espm::GetData<espm::ARMO>(0x13910, &provider);
    REQUIRE(data.baseRatingX100 == 500);
    REQUIRE(data.baseValue == 10);
    REQUIRE(data.weight == 1);
  }
  {
    // Hide Armor
    auto data = espm::GetData<espm::ARMO>(0x13911, &provider);
    REQUIRE(data.baseRatingX100 == 2000);
    REQUIRE(data.baseValue == 50);
    REQUIRE(data.weight == 5);
    REQUIRE(data.enchantmentFormId == 0);
  }
  {
    // Steel Plate Boots with fire resist
    auto data = espm::GetData<espm::ARMO>(0x1B401, &provider);
    REQUIRE(data.baseRatingX100 == 1400);
    REQUIRE(data.baseValue == 125);
    REQUIRE(data.weight == 9);
    REQUIRE(data.enchantmentFormId == 0xAD484); // fire resist 03
  }
}

TEST_CASE("ENCH and effects parsing", "[espm]")
{
  MyEspmProvider provider;
  {
    // EnchArmorResistFire03
    auto data = espm::GetData<espm::ENCH>(0xAD484, &provider);
    REQUIRE(data.effects.size() == 1);
    auto& effect = data.effects[0];
    REQUIRE(effect.effectId == 0x48C8B);
    REQUIRE(effect.areaOfEffect == 0);
    REQUIRE(effect.duration == 0);
    REQUIRE(effect.magnitude == 40);
  }
  {
    // EnchWeaponNightingaleBow04
    auto data = espm::GetData<espm::ENCH>(0xF6521, &provider);
    REQUIRE(data.effects.size() == 3);
    auto& effects = data.effects;
    REQUIRE(effects[0].effectId == 0x4605B); // EnchFrostDamageFFContact
    REQUIRE(effects[0].areaOfEffect == 0);
    REQUIRE(effects[0].duration == 0);
    REQUIRE(effects[0].magnitude == 25);

    REQUIRE(effects[1].effectId == 0x4605C); // EnchShockDamageFFContact
    REQUIRE(effects[1].areaOfEffect == 0);
    REQUIRE(effects[1].duration == 1);
    REQUIRE(effects[1].magnitude == 12);

    REQUIRE(effects[2].effectId == 0xB72A0); // FrostSlowFFContact
    REQUIRE(effects[2].areaOfEffect == 0);
    REQUIRE(effects[2].duration == 3);
    REQUIRE(effects[2].magnitude == 50);
  }
}

TEST_CASE("MGEF parsing", "[espm]")
{
  MyEspmProvider provider;
  auto data = espm::GetData<espm::MGEF>(0x51B15, &provider);
  REQUIRE(data.data.primaryAV == espm::ActorValue::DamageResist);
}

TEST_CASE("isFood flag is not set for heal potion", "[espm]")
{
  MyEspmProvider provider;
  auto data = espm::GetData<espm::ALCH>(0x0003eade, &provider);
  REQUIRE(data.isFood == false);
  REQUIRE(data.isPoison == false);
}

TEST_CASE("isFood flag is set for sweet roll", "[espm]")
{
  MyEspmProvider provider;
  auto data = espm::GetData<espm::ALCH>(0x00064B3D, &provider);
  REQUIRE(data.isFood == true);
  REQUIRE(data.isPoison == false);
}

// Thornswood #4507: the killmoves are idles in the game's idle tree, and the
// server picks one from them, so libespm reads IDLE. The numbers are the
// masters' own: List-KillMoveIdles.py (Thornswood) reads the same 4154 idles,
// 447 of them killmoves, from these files and from an AE install alike.
TEST_CASE("IDLE parsing: the idle tree and a killmove's conditions",
          "[espm][KillMove]")
{
  auto& br = GetEspmLoader().GetBrowser();
  espm::CompressedFieldsCache cache;

  const auto idles = br.GetDistinctRecordsByType("IDLE");
  REQUIRE(idles.size() == 4154);

  // Every idle by its load order id, to walk the tree up by ANAM.
  std::unordered_map<uint32_t, std::pair<std::string, uint32_t>> tree;
  for (const auto& idle : idles) {
    const auto data =
      reinterpret_cast<const espm::IDLE*>(idle.rec)->GetData(cache);
    tree[idle.ToGlobalId(idle.rec->GetId())] = {
      idle.rec->GetEditorId(cache), idle.ToGlobalId(data.parentId)
    };
  }

  auto isKillMove = [&](uint32_t id) {
    const auto lower = [](std::string s) {
      std::transform(s.begin(), s.end(), s.begin(),
                     [](unsigned char c) { return std::tolower(c); });
      return s;
    };
    const auto& self =
      reinterpret_cast<const espm::IDLE*>(br.LookupById(id).rec);
    if (lower(self->GetData(cache).animationEvent).find("killmove") !=
        std::string::npos) {
      return true;
    }
    std::set<uint32_t> seen;
    while (id && tree.count(id) && seen.insert(id).second) {
      if (lower(tree[id].first).find("killmove") != std::string::npos) {
        return true;
      }
      id = tree[id].second;
    }
    return false;
  };
  size_t killMoves = 0;
  for (const auto& [id, _] : tree) {
    killMoves += isKillMove(id) ? 1 : 0;
  }
  REQUIRE(killMoves == 447);

  // Dragonborn's benthic lurker killmove: its event, its parent, and the
  // weapon types it is for, which are ORed.
  auto lurker = br.LookupById(0x04030caa);
  REQUIRE(lurker.rec);
  REQUIRE(lurker.rec->GetType() == "IDLE");
  REQUIRE(lurker.rec->GetEditorId(cache) ==
          std::string("1HMBenthicLurkerKillMoves"));
  const auto lurkerData =
    reinterpret_cast<const espm::IDLE*>(lurker.rec)->GetData(cache);
  REQUIRE(lurkerData.animationEvent == "pa_KillMove1HMBenthicLurkerSlash");
  REQUIRE(lurker.ToGlobalId(lurkerData.parentId) == 0x04030ca9);
  REQUIRE(lurkerData.conditions.size() == 4);
  for (size_t i = 0; i < 4; ++i) {
    const auto& ctda = lurkerData.conditions[i].ctda;
    REQUIRE(ctda.functionIndex == 597); // GetEquippedItemType
    REQUIRE(ctda.GetOperator() == espm::CTDA::Operator::EqualTo);
    REQUIRE(ctda.comparisonValue == static_cast<float>(i + 1));
    REQUIRE(ctda.GetDefaultData().firstParameter == 1);
    REQUIRE(ctda.runOnType == espm::CTDA::RunOnTypeFlags::Subject);
    REQUIRE(ctda.GetFlags() ==
            (i < 3 ? espm::CTDA::Flags::OR : espm::CTDA::Flags::ANDORDEFAULT));
  }

  // Its chain up the tree ends at the attack action's root.
  std::vector<std::string> chain;
  for (uint32_t id = 0x04030caa; id && tree.count(id); id = tree[id].second) {
    chain.push_back(tree[id].first);
    REQUIRE(chain.size() < 16);
  }
  REQUIRE(chain ==
          std::vector<std::string>{
            "1HMBenthicLurkerKillMoves", "KillMoveBenthicLurkerRoot",
            "KillMoveFrontSideRoot00", "NonMountedCombatRight",
            "AttackRightRoot" });

  // KillMoveFrontSideRoot: a graph, 20 conditions, and a graph variable's
  // name in the string parameter after its condition.
  auto frontSide = br.LookupById(0x24cd4);
  REQUIRE(frontSide.rec);
  const auto frontSideData =
    reinterpret_cast<const espm::IDLE*>(frontSide.rec)->GetData(cache);
  REQUIRE(frontSideData.behaviorGraph ==
          "Actors\\Character\\Behaviors\\0_Master.hkx");
  REQUIRE(frontSideData.animationEvent.empty());
  REQUIRE(frontSide.ToGlobalId(frontSideData.parentId) == 0x01000991);
  REQUIRE(frontSideData.conditions.size() == 20);
  REQUIRE(frontSideData.conditions[0].ctda.functionIndex == 720);
  REQUIRE(frontSideData.conditions[0].firstStringParameter.empty());
  REQUIRE(frontSideData.conditions[1].ctda.functionIndex == 675);
  REQUIRE(frontSideData.conditions[1].firstStringParameter == "IsEquipping");
  REQUIRE(frontSideData.conditions[1].ctda.GetOperator() ==
          espm::CTDA::Operator::NotEqualTo);
}

// THORNSWOOD (Thornswood #8191). A quest's VMAD holds its stage fragments and
// its aliases' scripts after its own scripts, and a property can name one of
// a quest's aliases. Neither was read.
TEST_CASE("Reads a quest's stage fragments, its aliases' scripts and alias "
          "properties",
          "[espm]")
{
  auto& br = GetEspmLoader().GetBrowser();
  espm::CompressedFieldsCache cache;

  auto gateStop = br.LookupById(0xd1984); // DialogueWhiterunGuardGateStop
  REQUIRE(gateStop.rec->GetType() == "QUST");
  auto quest = reinterpret_cast<const espm::QUST*>(gateStop.rec);
  auto fragments = quest->GetFragments(cache);
  REQUIRE(fragments.stages.size() == 1);
  REQUIRE(fragments.stages[0].stage == 10);
  REQUIRE(fragments.stages[0].logIndex == 0);
  REQUIRE(fragments.stages[0].scriptName ==
          "QF_DialogueWhiterunGuardGateS_000D1984");
  REQUIRE(fragments.stages[0].fragmentName == "Fragment_2");
  REQUIRE(fragments.aliases.size() == 1);
  REQUIRE(fragments.aliases[0].aliasId == 6);
  REQUIRE(fragments.aliases[0].scriptData.scripts.size() == 1);
  REQUIRE(fragments.aliases[0].scriptData.scripts[0].scriptName ==
          "defaultsetstagealiasscript");

  auto aliases = quest->GetQuestAliases(cache);
  REQUIRE(aliases.size() == 1);
  REQUIRE(aliases[0].aliasID == 6);
  REQUIRE_FALSE(aliases[0].isLocationAlias);

  // DA06PreRitualSceneTrigger's Atub property is DA06's alias 0.
  auto trigger = br.LookupById(0xeab2a);
  espm::ScriptData scriptData;
  trigger.rec->GetScriptData(&scriptData, cache);
  REQUIRE(scriptData.scripts.size() == 1);
  bool found = false;
  for (auto& property : scriptData.scripts[0].properties) {
    if (property.name == "Atub") {
      found = true;
      REQUIRE(property.value.formId == 0x3b681);
      REQUIRE(property.value.aliasId == 0);
    }
    if (property.name == "DA06PreRitualScene") {
      REQUIRE(property.value.aliasId == -1);
    }
  }
  REQUIRE(found);
}

// THORNSWOOD (Thornswood #8375). What a quest alias is filled from: its
// fill fields and its own conditions, and a placed reference's and a cell's
// location, location ref types and linked references.
TEST_CASE("Reads a quest alias's fill and conditions, and the locations of "
          "references and cells",
          "[espm]")
{
  auto& br = GetEspmLoader().GetBrowser();
  espm::CompressedFieldsCache cache;

  auto aliasesOf = [&](uint32_t questId) {
    auto lookup = br.LookupById(questId);
    REQUIRE(lookup.rec->GetType() == "QUST");
    return reinterpret_cast<const espm::QUST*>(lookup.rec)
      ->GetQuestAliases(cache);
  };

  // DA06's DA06ShagrolHammerAlias (alias 20) is an object created in
  // alias 6's reference.
  auto da06 = aliasesOf(0x3b681);
  REQUIRE(da06.size() == 21);
  REQUIRE(da06[17].aliasID == 20);
  REQUIRE(da06[17].aliasCreatedObject == 0x223fb);
  REQUIRE(da06[17].hasCreateAt);
  REQUIRE(da06[17].createAtAlias == 6);
  REQUIRE(da06[17].createIn);
  REQUIRE(da06[17].conditions.empty());

  // MS14's Innkeeper is whoever its three conditions hold for; the quest's
  // other CTDA (its own, its stages') are not the alias's.
  auto ms14 = aliasesOf(0x25f3e);
  REQUIRE(ms14[5].aliasID == 8);
  REQUIRE(ms14[5].conditions.size() == 3);
  REQUIRE(ms14[5].conditions[0].ctda.functionIndex == 565);
  REQUIRE(ms14[5].conditions[1].ctda.functionIndex == 71);
  REQUIRE(ms14[5].conditions[2].ctda.functionIndex == 72);

  // CW's ExiledImperialMarker is location alias 9's reference of the
  // location ref type 0x1bdf1.
  auto cw = aliasesOf(0x19e53);
  REQUIRE(cw[9].isLocationAlias);
  REQUIRE(cw[9].locationID == 9);
  REQUIRE(cw[10].aliasID == 10);
  REQUIRE(cw[10].hasReferenceAliasLocation);
  REQUIRE(cw[10].referenceAliasLocation == 9);
  REQUIRE(cw[10].aliasReferenceType == 0x1bdf1);

  // A placed reference is a REFR, or an ACHR for an actor; the REFR reader
  // reads the fields both have (QuestAliasAsRefr).
  auto refData = [&](uint32_t refId) {
    auto lookup = br.LookupById(refId);
    REQUIRE(lookup.rec);
    const auto type = lookup.rec->GetType();
    REQUIRE((type == "REFR" || type == "ACHR"));
    return reinterpret_cast<const espm::REFR*>(lookup.rec)->GetData(cache);
  };

  // The marker has the type and no location of its own: its cell's is its.
  auto marker = refData(0x72142);
  REQUIRE(marker.persistentLocationId == 0);
  REQUIRE(marker.locationRefTypeIds == std::vector<uint32_t>{ 0x1bdf1 });
  REQUIRE(marker.linkedRefs.empty());

  // 0x38045, the actor CWObj's alias 5 takes in CWFieldCOImperialRiftCamp
  // (an ACHR): a persistent location and two linked references.
  auto riftCamp = refData(0x38045);
  REQUIRE(riftCamp.persistentLocationId == 0x1926e);
  REQUIRE(riftCamp.locationRefTypeIds == std::vector<uint32_t>{ 0x205cc });
  REQUIRE(riftCamp.linkedRefs.size() == 2);
  REQUIRE(riftCamp.linkedRefs[0] ==
          std::pair<uint32_t, uint32_t>(0xc4a96, 0x9698b));
  REQUIRE(riftCamp.linkedRefs[1] ==
          std::pair<uint32_t, uint32_t>(0xc4a95, 0xc4abb));

  auto cellData = [&](uint32_t cellId) {
    auto lookup = br.LookupById(cellId);
    REQUIRE(lookup.rec->GetType() == "CELL");
    return reinterpret_cast<const espm::CELL*>(lookup.rec)->GetData(cache);
  };
  // SolitudeJusticiarsHeadquarters is in SolitudeBluePalaceLocation.
  auto headquarters = cellData(0x71ffe);
  REQUIRE(headquarters.locationId == 0x20086);
  REQUIRE_FALSE(headquarters.hasGrid);
}

// THORNSWOOD (Thornswood #8376). A quest stage's log entries carry
// conditions (CTDA, with CIS2 for GetVMQuestVariable's variable name), which
// the server reads to pick the entries whose fragments run.
TEST_CASE("Reads the conditions of a quest stage's log entries", "[espm]")
{
  auto& br = GetEspmLoader().GetBrowser();
  espm::CompressedFieldsCache cache;

  const auto stageOf = [&](uint32_t questId, int32_t index) {
    auto lookup = br.LookupById(questId);
    REQUIRE(lookup.rec);
    REQUIRE(lookup.rec->GetType() == "QUST");
    auto quest = reinterpret_cast<const espm::QUST*>(lookup.rec);
    for (auto& stage : quest->GetQuestStages(cache)) {
      if (stage.journalIndex && stage.journalIndex->index == index) {
        return stage;
      }
    }
    FAIL("no such stage");
    return espm::QUST::QuestStage();
  };

  // MQ204 stage 200: the second entry asks whether the player carries the
  // Elder Scroll (0x2d513).
  auto mq204 = stageOf(0x2d515, 200);
  REQUIRE(mq204.logEntries.size() == 2);
  REQUIRE(mq204.logEntries[0].conditions.empty());
  REQUIRE(mq204.logEntries[0].logFlags &
          espm::QUST::QuestStage::QuestLogEntry::CompleteQuest);
  REQUIRE(mq204.logEntries[1].conditions.size() == 1);
  const auto& itemCount = mq204.logEntries[1].conditions[0].ctda;
  REQUIRE(itemCount.functionIndex == 47); // GetItemCount
  REQUIRE(itemCount.GetOperator() ==
          espm::CTDA::Operator::GreaterThenOrEqualTo);
  REQUIRE(itemCount.comparisonValue == 1.f);
  REQUIRE(itemCount.GetDefaultData().firstParameter == 0x2d513);
  REQUIRE(itemCount.runOnType == espm::CTDA::RunOnTypeFlags::Reference);
  REQUIRE(itemCount.reference == 0x14);

  // MQ101 stage 250: one entry for each faction path, by a variable of the
  // quest's script.
  auto mq101 = stageOf(0x3372b, 250);
  REQUIRE(mq101.logEntries.size() == 3);
  REQUIRE(mq101.logEntries[0].conditions.empty());
  for (size_t i = 1; i <= 2; ++i) {
    REQUIRE(mq101.logEntries[i].conditions.size() == 1);
    const auto& condition = mq101.logEntries[i].conditions[0];
    REQUIRE(condition.ctda.functionIndex == 629); // GetVMQuestVariable
    REQUIRE(condition.ctda.GetDefaultData().firstParameter == 0x3372b);
    REQUIRE(condition.ctda.comparisonValue == static_cast<float>(i));
    REQUIRE(condition.secondStringParameter == "::FactionPath_var");
  }

  // Across the five masters, as measured for the issue.
  size_t manyEntries = 0, conditioned = 0;
  for (auto& lookup : br.GetDistinctRecordsByType("QUST")) {
    auto quest = reinterpret_cast<const espm::QUST*>(lookup.rec);
    for (auto& stage : quest->GetQuestStages(cache)) {
      if (stage.logEntries.size() > 1) {
        ++manyEntries;
      }
      if (std::any_of(stage.logEntries.begin(), stage.logEntries.end(),
                      [](auto& entry) { return !entry.conditions.empty(); })) {
        ++conditioned;
      }
    }
  }
  REQUIRE(manyEntries == 172);
  REQUIRE(conditioned == 114);
}
