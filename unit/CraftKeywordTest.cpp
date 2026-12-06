// Thornswood #4695. A bench's keywords are compared with a recipe's bench
// keyword by global id. A record's KWDA names each keyword by its own
// plugin's master list, so a bench whose keyword is its own plugin's matched
// no recipe unless that plugin's place in the load order equalled its number
// of masters. On the live server every craft at Thornswood-Content.esp's
// woodworking bench was "Recipe candidate not usable" and came to the
// gamemode as a craft with no recipe, while the same plugin's recipes at a
// Skyrim.esm forge were usable. These tests build small plugins in memory,
// so they need no game data.
#include "CraftService.h"
#include "libespm/Browser.h"
#include "libespm/COBJ.h"
#include "libespm/Combiner.h"
#include <catch2/catch_all.hpp>
#include <memory>
#include <string>
#include <vector>

namespace {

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
    browsers.push_back(std::make_unique<espm::Browser>(
      bytes.back()->data(), bytes.back()->size()));
    combiner.AddSource(browsers.back().get(), fileName);
  }
};

// Base.esm, then a plugin that only takes a place in the load order, then
// Bench.esp with Base.esm as its one master. Bench.esp's own forms are
// 0x01xxxxxx in its records and 0x02xxxxxx once loaded, which is the
// woodworking bench's case: Thornswood-Content.esp loads at 0x20 with far
// fewer masters than that.
std::unique_ptr<espm::CombineBrowser> Load(Plugins& p)
{
  p.Add("Base.esm",
        Tes4({}) + Group("KYWD", Keyword(0x800, "BaseForgeKeyword")) +
          Group("MISC", Item(0x801, "Firewood")));
  p.Add("Filler.esp",
        Tes4({ "Base.esm" }) + Group("MISC", Item(0x01000900, "Filler")));
  p.Add("Bench.esp",
        Tes4({ "Base.esm" }) +
          Group("KYWD", Keyword(0x01000800, "OwnBenchKeyword")) +
          Group("FURN",
                Bench(0x01000801, "OwnBench", 0x01000800) +
                  Bench(0x01000802, "BenchWithBaseKeyword", 0x00000800)) +
          Group("MISC", Item(0x01000803, "Flute")) +
          Group("COBJ", Recipe(0x01000804, 0x801, 0x01000800, 0x01000803)));
  return p.combiner.Combine();
}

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

  const auto ids = CraftService::WorkbenchKeywordIds(bench, cache);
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
  REQUIRE(CraftService::WorkbenchKeywordIds(bench, cache) ==
          std::vector<uint32_t>{ 0x00000800 });
  REQUIRE(
    CraftService::WorkbenchKeywordIds(espm::LookupResult(), cache).empty());
}
