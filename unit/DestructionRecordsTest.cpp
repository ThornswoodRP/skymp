#include "TestUtils.hpp"
#include "libespm/Destruction.h"
#include "libespm/EXPL.h"
#include "libespm/GroupUtils.h"
#include "libespm/Loader.h"
#include "libespm/REFR.h"
#include <algorithm>
#include <catch2/catch_all.hpp>
#include <cctype>
#include <cstring>
#include <iostream>
#include <map>
#include <set>
#include <sstream>
#include <string>

extern espm::Loader& GetEspmLoader();

// THORNSWOOD (Thornswood #8582). Skyrim's oil pools and hanging oil lamps
// work by destruction stages and explosions: a lamp hit by an arrow falls,
// its explosion hits the oil under it, and the pool's TrapOilPool script
// burns by its own stages. The server reads those stages and explosions from
// the records (libespm Destruction.h, EXPL.h). These cases hold that it reads
// what the masters carry, and print the Bleak Falls Barrow traps' records as
// the server sees them, so the run's log is the measurement of the lamp's
// script, stages and explosion.

// Everything here is in the file's own namespace: the tests are compiled
// eight files to one (cmake/thornswood_unity_build.cmake).
namespace DestructionRecordsTest {
namespace {

std::string Lower(std::string s)
{
  std::transform(s.begin(), s.end(), s.begin(),
                 [](unsigned char c) { return std::tolower(c); });
  return s;
}

std::string Hex(uint32_t id)
{
  std::stringstream ss;
  ss << std::hex << id;
  return ss.str();
}

std::string EditorId(const espm::LookupResult& lookup)
{
  if (!lookup.rec) {
    return "(none)";
  }
  const char* editorId =
    lookup.rec->GetEditorId(GetEspmLoader().GetBrowser().GetCache());
  return editorId ? editorId : "";
}

std::string Describe(uint32_t globalId)
{
  if (!globalId) {
    return "none";
  }
  const auto lookup = GetEspmLoader().GetBrowser().LookupById(globalId);
  if (!lookup.rec) {
    return Hex(globalId) + " (missing)";
  }
  return Hex(globalId) + " " + lookup.rec->GetType().ToString() + " " +
    EditorId(lookup);
}

std::string DescribeProperty(const espm::LookupResult& owner,
                             const espm::Property& property)
{
  std::stringstream ss;
  ss << property.name << "=";
  switch (property.type) {
    case espm::Property::Type::Object:
      ss << Describe(owner.ToGlobalId(property.value.formId));
      break;
    case espm::Property::Type::Int:
      ss << property.value.integer;
      break;
    case espm::Property::Type::Float:
      ss << property.value.floatingPoint;
      break;
    case espm::Property::Type::Bool:
      ss << (property.value.boolean ? "true" : "false");
      break;
    case espm::Property::Type::String:
      ss << std::string(property.value.str.data, property.value.str.length);
      break;
    case espm::Property::Type::ObjectArray:
      ss << "[";
      for (const auto& v : property.array) {
        ss << Describe(owner.ToGlobalId(v.formId)) << ";";
      }
      ss << "]";
      break;
    default:
      ss << "(type " << static_cast<int>(property.type) << ")";
      break;
  }
  return ss.str();
}

std::string DescribeScripts(const espm::LookupResult& lookup)
{
  espm::ScriptData scriptData;
  lookup.rec->GetScriptData(&scriptData,
                            GetEspmLoader().GetBrowser().GetCache());
  std::stringstream ss;
  for (const auto& script : scriptData.scripts) {
    ss << " script " << script.scriptName << " {";
    for (const auto& property : script.properties) {
      ss << " " << DescribeProperty(lookup, property);
    }
    ss << " }";
  }
  return ss.str();
}

std::string DescribeExplosion(uint32_t globalId)
{
  const auto lookup = GetEspmLoader().GetBrowser().LookupById(globalId);
  if (!lookup.rec || lookup.rec->GetType() != "EXPL") {
    return Describe(globalId);
  }
  const auto data = reinterpret_cast<const espm::EXPL*>(lookup.rec)
                      ->GetData(GetEspmLoader().GetBrowser().GetCache());
  std::stringstream ss;
  ss << Describe(globalId) << " {damage " << data.damage << " radius "
     << data.radius << " force " << data.force << " flags 0x" << std::hex
     << data.flags << std::dec << " placed "
     << Describe(lookup.ToGlobalId(data.placedObject)) << " enchantment "
     << Describe(lookup.ToGlobalId(data.enchantment)) << " data "
     << data.dataSize << " bytes}";
  return ss.str();
}

std::string DescribeDestruction(const espm::LookupResult& lookup)
{
  const auto data = espm::GetDestructionData(
    lookup.rec, GetEspmLoader().GetBrowser().GetCache());
  if (!data.present) {
    return " no destruction";
  }
  std::stringstream ss;
  ss << " destruction {health " << data.health << " count "
     << static_cast<int>(data.count) << " flags "
     << static_cast<int>(data.flags);
  for (const auto& stage : data.stages) {
    ss << " | stage index " << static_cast<int>(stage.index) << " at "
       << static_cast<int>(stage.healthPercent) << "% model stage "
       << static_cast<int>(stage.modelDamageStage) << " flags "
       << static_cast<int>(stage.flags) << " self damage "
       << stage.selfDamagePerSecond << "/s explosion "
       << DescribeExplosion(lookup.ToGlobalId(stage.explosion)) << " debris "
       << Describe(lookup.ToGlobalId(stage.debris)) << " x"
       << stage.debrisCount << " model " << stage.model;
  }
  ss << " }";
  return ss.str();
}

bool HasScript(const espm::LookupResult& lookup, const char* name)
{
  espm::ScriptData scriptData;
  lookup.rec->GetScriptData(&scriptData,
                            GetEspmLoader().GetBrowser().GetCache());
  for (const auto& script : scriptData.scripts) {
    if (!Lower(script.scriptName).compare(Lower(name))) {
      return true;
    }
  }
  return false;
}

}

TEST_CASE("Destruction: oil pools carry the stages TrapOilPool burns by",
          "[espm][Destruction]")
{
  auto& br = GetEspmLoader().GetBrowser();
  size_t pools = 0;
  for (const char* type : { "ACTI", "MSTT", "LIGH", "FURN", "CONT" }) {
  for (const auto& lookup : br.GetDistinctRecordsByType(type)) {
    if (!HasScript(lookup, "TrapOilPool")) {
      continue;
    }
    ++pools;
    const auto data = espm::GetDestructionData(lookup.rec, br.GetCache());
    std::cout << "THORNSWOOD-8582 pool base "
              << Describe(lookup.ToGlobalId(lookup.rec->GetId()))
              << DescribeScripts(lookup) << DescribeDestruction(lookup)
              << std::endl;
    REQUIRE(data.present);
    REQUIRE(data.health > 0);
    // TrapOilPool's OnDestructionStageChanged places its explosion at stage
    // 2 and puts the pool out at stage 3.
    REQUIRE(data.stages.size() >= 3);
  }
  }
  REQUIRE(pools > 0);
}

TEST_CASE("Destruction: the Bleak Falls Barrow traps as the server reads them",
          "[espm][Destruction]")
{
  auto& br = GetEspmLoader().GetBrowser();
  auto& cache = br.GetCache();

  struct Placed
  {
    uint32_t refId = 0;
    espm::LookupResult ref;
    espm::LookupResult base;
    espm::REFR::Data data;
  };
  std::map<uint32_t, std::vector<Placed>> byCell;
  std::set<uint32_t> cellsWithPools;

  for (const auto& lookup : br.GetDistinctRecordsByType("REFR")) {
    if (lookup.rec->GetType() != "REFR") {
      continue;
    }
    const auto data =
      reinterpret_cast<const espm::REFR*>(lookup.rec)->GetData(cache);
    const auto base = br.LookupById(lookup.ToGlobalId(data.baseId));
    if (!base.rec) {
      continue;
    }
    const uint32_t cell = lookup.ToGlobalId(espm::GetWorldOrCell(br, lookup.rec));
    espm::ScriptData baseScripts;
    base.rec->GetScriptData(&baseScripts, cache);
    espm::ScriptData refScripts;
    lookup.rec->GetScriptData(&refScripts, cache);
    const bool destructible =
      espm::GetDestructionData(base.rec, cache).present;
    if (!destructible && baseScripts.scripts.empty() &&
        refScripts.scripts.empty()) {
      continue;
    }
    if (HasScript(base, "TrapOilPool")) {
      cellsWithPools.insert(cell);
    }
    byCell[cell].push_back(
      Placed{ lookup.ToGlobalId(lookup.rec->GetId()), lookup, base, data });
  }

  size_t printed = 0;
  for (uint32_t cell : cellsWithPools) {
    const auto cellLookup = br.LookupById(cell);
    const std::string cellEditorId = EditorId(cellLookup);
    if (Lower(cellEditorId).find("bleakfalls") == std::string::npos) {
      continue;
    }
    for (const auto& placed : byCell[cell]) {
      std::stringstream ss;
      ss << "THORNSWOOD-8582 cell " << Hex(cell) << " " << cellEditorId
         << " ref " << Hex(placed.refId) << " base "
         << Describe(placed.ref.ToGlobalId(placed.data.baseId)) << " flags 0x"
         << std::hex << placed.ref.rec->GetFlags() << std::dec;
      if (placed.data.loc) {
        ss << " at " << placed.data.loc->pos[0] << ","
           << placed.data.loc->pos[1] << "," << placed.data.loc->pos[2];
      }
      if (placed.data.linkedRefId) {
        ss << " linked " << Describe(placed.ref.ToGlobalId(placed.data.linkedRefId));
      }
      for (const auto& [keyword, linked] : placed.data.linkedRefs) {
        ss << " linked[" << Describe(placed.ref.ToGlobalId(keyword)) << "] "
           << Hex(placed.ref.ToGlobalId(linked));
      }
      for (const auto& parent : placed.data.activationParents) {
        ss << " activation parent " << Hex(placed.ref.ToGlobalId(parent.refrId));
      }
      ss << DescribeScripts(placed.base) << " ref" << DescribeScripts(placed.ref)
         << DescribeDestruction(placed.base);
      std::cout << ss.str() << std::endl;
      ++printed;
    }
  }
  REQUIRE(printed > 0);
}

}
