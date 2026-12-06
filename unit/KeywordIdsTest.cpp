// Thornswood #8097 and #8116. A record's KWDA names each keyword by its own
// plugin's master list, and everything that reads keywords compares them, or
// looks them up, by global id. A caller that forgot to map them read a
// plugin's own keyword as another record or none: a bench whose keyword is
// its own plugin's matched no recipe (on the live server every craft at
// Thornswood-Content.esp's woodworking bench was "Recipe candidate not
// usable"), and a swing's stamina (AnimationSystem) and the damage formula
// (SweetPieDamageFormula) named a weapon's own keyword wrongly. Every reader
// now goes through LookupResult::GetGlobalKeywordIds. These tests build small
// plugins in memory, so they need no game data.
#include "libespm/Browser.h"
#include "libespm/COBJ.h"
#include "libespm/Combiner.h"
#include <catch2/catch_all.hpp>
#include <memory>
#include <string>
#include <vector>

// Its own named namespace, tests included: the unit tests build as one
// unity source, where another test's helpers of the same names
// (LightPluginsTest.cpp) sit in the same translation unit.
namespace keyword_ids_test {

void U16(std::string& s, uint16_t v)
{
  s.append(reinterpret_cast<const char*>(&v), 2);
}
void U32(std::string& s, uint32_t v)
{
  s.append(reinterpret_cast<const char*>(&v), 4);
}
std::string Field(const char* type, const std::string& data)
{
  std::string s(type, 4);
  U16(s, static_cast<uint16_t>(data.size()));
  return s + data;
}
std::string Z(const std::string& v)
{
  return v + std::string(1, '\0');
}
std::string Id(uint32_t v)
{
  std::string s;
  U32(s, v);
  return s;
}
std::string Record(const char* type, uint32_t id, const std::string& fields)
{
  std::string s(type, 4);
  U32(s, static_cast<uint32_t>(fields.size()));
  U32(s, 0);
  U32(s, id);
  U32(s, 0);
  U16(s, 44);
  U16(s, 0);
  return s + fields;
}
std::string Group(const char* label, const std::string& records)
{
  std::string s("GRUP", 4);
  U32(s, static_cast<uint32_t>(24 + records.size()));
  s.append(label, 4);
  U32(s, 0);
  U32(s, 0);
  U32(s, 0);
  return s + records;
}
std::string Tes4(const std::vector<std::string>& masters)
{
  std::string hedr;
  float version = 1.7f;
  hedr.append(reinterpret_cast<const char*>(&version), 4);
  U32(hedr, 0);
  U32(hedr, 0x800);
  std::string fields = Field("HEDR", hedr);
  for (auto& m : masters) {
    fields += Field("MAST", Z(m)) + Field("DATA", std::string(8, '\0'));
  }
  return Record("TES4", 0, fields);
}
std::string Keyword(uint32_t id, const char* edid)
{
  return Record("KYWD", id, Field("EDID", Z(edid)));
}
std::string Bench(uint32_t id, const char* edid, uint32_t keyword)
{
  return Record("FURN", id,
                Field("EDID", Z(edid)) + Field("KSIZ", Id(1)) +
                  Field("KWDA", Id(keyword)));
}
std::string Weapon(uint32_t id, const char* edid,
                   const std::vector<uint32_t>& keywords)
{
  std::string kwda;
  for (uint32_t k : keywords) {
    kwda += Id(k);
  }
  return Record("WEAP", id,
                Field("EDID", Z(edid)) +
                  Field("KSIZ", Id(static_cast<uint32_t>(keywords.size()))) +
                  Field("KWDA", kwda));
}
std::string Item(uint32_t id, const char* edid)
{
  return Record("MISC", id, Field("EDID", Z(edid)));
}
std::string Recipe(uint32_t id, uint32_t input, uint32_t bench,
                   uint32_t output)
{
  std::string nam1;
  U16(nam1, 1);
  return Record("COBJ", id,
                Field("EDID", Z("OwnRecipe")) + Field("COCT", Id(1)) +
                  Field("CNTO", Id(input) + Id(1)) + Field("BNAM", Id(bench)) +
                  Field("CNAM", Id(output)) + Field("NAM1", nam1));
}

// Owns the bytes and browsers a Combiner reads.
struct Plugins
{
  std::vector<std::unique_ptr<std::string>> bytes;
  std::vector<std::unique_ptr<espm::Browser>> browsers;
  espm::Combiner combiner;

  void Add(const char* fileName, std::string content)
  {
    bytes.push_back(std::make_unique<std::string>(std::move(content)));
    browsers.push_back(std::make_unique<espm::Browser>(bytes.back()->data(),
                                                       bytes.back()->size()));
    combiner.AddSource(browsers.back().get(), fileName);
  }
};

// Base.esm, then a plugin that only takes a place in the load order, then
// Bench.esp with Base.esm as its one master. Bench.esp's own forms are
// 0x01xxxxxx in its records and 0x02xxxxxx once loaded, which is the
// woodworking bench's case: Thornswood-Content.esp loads at 0x20 with far
// fewer masters than that. Its weapon carries its own keyword and Base's.
std::unique_ptr<espm::CombineBrowser> Load(Plugins& p)
{
  p.Add("Base.esm",
        Tes4({}) +
          Group("KYWD",
                Keyword(0x800, "BaseForgeKeyword") +
                  Keyword(0x802, "BaseWeapTypeSword")) +
          Group("MISC", Item(0x801, "Firewood")));
  p.Add("Filler.esp",
        Tes4({ "Base.esm" }) +
          Group("KYWD", Keyword(0x01000805, "FillerKeyword")) +
          Group("MISC", Item(0x01000900, "Filler")));
  p.Add(
    "Bench.esp",
    Tes4({ "Base.esm" }) +
      Group("KYWD",
            Keyword(0x01000800, "OwnBenchKeyword") +
              Keyword(0x01000805, "OwnWeapTypeFlute")) +
      Group("FURN",
            Bench(0x01000801, "OwnBench", 0x01000800) +
              Bench(0x01000802, "BenchWithBaseKeyword", 0x00000800)) +
      Group("MISC", Item(0x01000803, "Flute")) +
      Group("WEAP",
            Weapon(0x01000806, "OwnFluteBlade", { 0x01000805, 0x00000802 })) +
      Group("COBJ", Recipe(0x01000804, 0x801, 0x01000800, 0x01000803)));
  return p.combiner.Combine();
}

TEST_CASE("A bench's own keyword is named by its global id (Thornswood #4695)",
          "[Craft]")
{
  Plugins p;
  auto br = Load(p);
  espm::CompressedFieldsCache cache;

  const auto bench = br->LookupById(0x02000801);
  REQUIRE(bench.rec);
  REQUIRE(bench.rec->GetType() == "FURN");

  const auto recipe = br->LookupById(0x02000804);
  REQUIRE(recipe.rec);
  REQUIRE(recipe.rec->GetType() == "COBJ");
  const auto data =
    reinterpret_cast<const espm::COBJ*>(recipe.rec)->GetData(cache);
  // What ConsiderRecipeCandidate compares with.
  const uint32_t recipeBench = recipe.ToGlobalId(data.benchKeywordId);
  REQUIRE(recipeBench == 0x02000800);
  REQUIRE(br->LookupById(recipeBench).rec);

  // The record as it is: the keyword by Bench.esp's own master list. This is
  // what WorkOut compared before, and it never equals the recipe's.
  const auto raw = bench.rec->GetKeywordIds(cache);
  REQUIRE(raw == std::vector<uint32_t>{ 0x01000800 });
  REQUIRE(raw[0] != recipeBench);

  const auto ids = bench.GetGlobalKeywordIds(cache);
  REQUIRE(ids == std::vector<uint32_t>{ recipeBench });
}

TEST_CASE("A bench carrying a master's keyword keeps that keyword's id "
          "(Thornswood #4695)",
          "[Craft]")
{
  Plugins p;
  auto br = Load(p);
  espm::CompressedFieldsCache cache;

  const auto bench = br->LookupById(0x02000802);
  REQUIRE(bench.rec);
  REQUIRE(bench.GetGlobalKeywordIds(cache) ==
          std::vector<uint32_t>{ 0x00000800 });
  REQUIRE(espm::LookupResult().GetGlobalKeywordIds(cache).empty());
}

// What AnimationSystem::GetWeaponKeywordFormIds and SweetPieDamageFormula
// read: the weapon's keyword ids, then each keyword's editor id by LookupById
// (espm::GetData<KYWD>), matched against the stamina and damage settings.
std::vector<std::string> KeywordEditorIds(const espm::CombineBrowser& br,
                                          const std::vector<uint32_t>& ids,
                                          espm::CompressedFieldsCache& cache)
{
  std::vector<std::string> res;
  for (uint32_t id : ids) {
    const auto keyword = br.LookupById(id).rec;
    const char* editorId = keyword ? keyword->GetEditorId(cache) : nullptr;
    res.push_back(editorId ? editorId : "");
  }
  return res;
}

TEST_CASE("A weapon's own keyword is named by its global id "
          "(Thornswood #8116)",
          "[AnimationSystem]")
{
  Plugins p;
  auto br = Load(p);
  espm::CompressedFieldsCache cache;

  const auto weapon = br->LookupById(0x02000806);
  REQUIRE(weapon.rec);
  REQUIRE(weapon.rec->GetType() == "WEAP");

  // The record as it is. Its own keyword's raw id is Filler.esp's keyword
  // once loaded, so the old read named the wrong keyword.
  const auto raw = weapon.rec->GetKeywordIds(cache);
  REQUIRE(raw == std::vector<uint32_t>{ 0x01000805, 0x00000802 });
  REQUIRE(KeywordEditorIds(*br, raw, cache) ==
          std::vector<std::string>{ "FillerKeyword", "BaseWeapTypeSword" });

  const auto ids = weapon.GetGlobalKeywordIds(cache);
  REQUIRE(ids == std::vector<uint32_t>{ 0x02000805, 0x00000802 });
  REQUIRE(KeywordEditorIds(*br, ids, cache) ==
          std::vector<std::string>{ "OwnWeapTypeFlute", "BaseWeapTypeSword" });
}

}
