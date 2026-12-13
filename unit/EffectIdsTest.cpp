// Thornswood #8378. An effect list's EFID names each magic effect by its own
// plugin's master list, as KWDA names keywords (KeywordIdsTest.cpp), and
// everything that applies an effect looks it up by global id: ApplyMagicEffect
// (espm::GetData<MGEF>), the effect's own scripts (MagicEffectScripts), the
// actor's saved active effects and the damage formulas. Read raw, a plugin's
// own magic effect was another record or none. Every reader now goes through
// LookupResult::GetGlobalEffects. These tests build small plugins in memory,
// so they need no game data.
#include "libespm/Browser.h"
#include "libespm/Combiner.h"
#include "libespm/INGR.h"
#include <catch2/catch_all.hpp>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

// Its own named namespace, tests included: the unit tests build as one
// unity source, where other tests' helpers of the same names sit in the same
// translation unit.
namespace effect_ids_test {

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
std::string Efit(float magnitude, uint32_t area, uint32_t duration)
{
  std::string s(reinterpret_cast<const char*>(&magnitude), 4);
  U32(s, area);
  U32(s, duration);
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
std::string MagicEffect(uint32_t id, const char* edid)
{
  return Record("MGEF", id, Field("EDID", Z(edid)));
}
struct EffectIn
{
  uint32_t id;
  float magnitude;
  uint32_t duration;
};
std::string WithEffects(const char* type, uint32_t id, const char* edid,
                        const std::vector<EffectIn>& effects)
{
  std::string fields = Field("EDID", Z(edid));
  for (auto& e : effects) {
    fields += Field("EFID", Id(e.id)) +
      Field("EFIT", Efit(e.magnitude, 0, e.duration));
  }
  return Record(type, id, fields);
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
// Herbs.esp with Base.esm as its one master. Herbs.esp's own forms are
// 0x01xxxxxx in its records and 0x02xxxxxx once loaded, so its own magic
// effect read raw is Filler.esp's. Its ingredient's first effect is its own,
// its second Base's; its potion's first is Base's, its second its own.
std::unique_ptr<espm::CombineBrowser> Load(Plugins& p)
{
  p.Add("Base.esm",
        Tes4({}) + Group("MGEF", MagicEffect(0x800, "BaseRestoreHealth")));
  p.Add("Filler.esp",
        Tes4({ "Base.esm" }) +
          Group("MGEF", MagicEffect(0x01000800, "FillerEffect")));
  p.Add(
    "Herbs.esp",
    Tes4({ "Base.esm" }) +
      Group("MGEF", MagicEffect(0x01000800, "OwnBitterTongue")) +
      Group("INGR",
            WithEffects("INGR", 0x01000801, "OwnRoot",
                        { { 0x01000800, 2.f, 5 }, { 0x00000800, 3.f, 0 } }) +
              Record("INGR", 0x01000803,
                     Field("EDID", Z("BadRoot")) +
                       Field("EFIT", Efit(1.f, 0, 0)))) +
      Group(
        "ALCH",
        WithEffects("ALCH", 0x01000802, "OwnTonic",
                    { { 0x00000800, 25.f, 0 }, { 0x01000800, 4.f, 10 } })));
  return p.combiner.Combine();
}

std::vector<uint32_t> Ids(const std::vector<espm::Effects::Effect>& effects)
{
  std::vector<uint32_t> res;
  for (auto& e : effects) {
    res.push_back(e.effectId);
  }
  return res;
}

std::vector<std::string> EditorIds(const espm::CombineBrowser& br,
                                   const std::vector<uint32_t>& ids,
                                   espm::CompressedFieldsCache& cache)
{
  std::vector<std::string> res;
  for (uint32_t id : ids) {
    const auto rec = br.LookupById(id).rec;
    const char* editorId = rec ? rec->GetEditorId(cache) : nullptr;
    res.push_back(editorId ? editorId : "");
  }
  return res;
}

TEST_CASE("An ingredient's own magic effect is named by its global id "
          "(Thornswood #8378)",
          "[espm]")
{
  Plugins p;
  auto br = Load(p);
  espm::CompressedFieldsCache cache;

  const auto root = br->LookupById(0x02000801);
  REQUIRE(root.rec);
  REQUIRE(root.rec->GetType() == "INGR");

  // The record as it is: its own effect read raw is Filler.esp's.
  const auto raw =
    reinterpret_cast<const espm::INGR*>(root.rec)->GetData(cache).effects;
  REQUIRE(Ids(raw) == std::vector<uint32_t>{ 0x01000800, 0x00000800 });
  REQUIRE(EditorIds(*br, Ids(raw), cache) ==
          std::vector<std::string>{ "FillerEffect", "BaseRestoreHealth" });

  const auto effects = root.GetGlobalEffects(cache);
  REQUIRE(Ids(effects) == std::vector<uint32_t>{ 0x02000800, 0x00000800 });
  REQUIRE(EditorIds(*br, Ids(effects), cache) ==
          std::vector<std::string>{ "OwnBitterTongue", "BaseRestoreHealth" });
  // Only the ids change.
  REQUIRE(effects[0].magnitude == 2.f);
  REQUIRE(effects[0].duration == 5);
  REQUIRE(effects[1].magnitude == 3.f);
  REQUIRE(effects[1].duration == 0);
}

TEST_CASE("A potion's effects are named by their global ids, a master's "
          "kept (Thornswood #8378)",
          "[espm]")
{
  Plugins p;
  auto br = Load(p);
  espm::CompressedFieldsCache cache;

  const auto tonic = br->LookupById(0x02000802);
  REQUIRE(tonic.rec);
  REQUIRE(tonic.rec->GetType() == "ALCH");
  const auto effects = tonic.GetGlobalEffects(cache);
  REQUIRE(Ids(effects) == std::vector<uint32_t>{ 0x00000800, 0x02000800 });
  REQUIRE(effects[0].magnitude == 25.f);
  REQUIRE(effects[1].duration == 10);

  REQUIRE(espm::LookupResult().GetGlobalEffects(cache).empty());
}

TEST_CASE("A bad effect list throws instead of reading past it "
          "(Thornswood #8378)",
          "[espm]")
{
  Plugins p;
  auto br = Load(p);
  espm::CompressedFieldsCache cache;

  // An EFIT with no EFID before it. It was read into an effect that did not
  // exist, and the throw that followed left a noexcept function, which ends
  // the program.
  const auto bad = br->LookupById(0x02000803);
  REQUIRE(bad.rec);
  REQUIRE_THROWS_AS(bad.GetGlobalEffects(cache), std::runtime_error);
  REQUIRE_THROWS_AS(
    reinterpret_cast<const espm::INGR*>(bad.rec)->GetData(cache),
    std::runtime_error);
}

}
