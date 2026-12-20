/*
  THORNSWOOD: THE SERVER MECHANICS PACKAGE'S RECIPE EDITOR, SERVER HALF.

  The package's skymp5-server/cpp/addon/CraftingEditorApi.cpp, adapted to
  this fork. The gamemode reaches both as mp.<name>:

    getCraftingEditorCatalog()   a JSON string {rows, choices}: every recipe
        (COBJ with an output, a bench keyword and 1 to 32 inputs, tempering
        left out) with its record's own inputs, output, count, bench and
        gates, and every item and keyword a recipe may name instead.
    setCraftingEditorOverrides(snapshotJson)   {"recipes": [{id, enabled,
        inputs: [{id, count}], output, count, station, gates: [GLOB id] |
        null, replaceNativeConditions?}]}, checked whole and then put in
        WorldState::runtimeCrafting at once. CraftService matches, places
        and works an edited recipe as edited.

  Ids in a snapshot are global (the load order's), and descriptors in the
  catalog are FormDesc strings. A gate is a GLOB whose editor id
  ProfessionCraftingGates.cpp knows; a recipe whose own conditions are
  anything but such gates keeps them unless the edit says to replace them.
*/
#include "ScampServer.h"

#include "FormDesc.h"
#include "NapiHelper.h"
#include "PartOne.h"
#include "ProfessionCraftingGates.h"
#include "WorldState.h"
#include "libespm/IterateFields.h"
#include "libespm/Utils.h"
#include "libespm/espm.h"

#include <cmath>
#include <cstring>
#include <nlohmann/json.hpp>
#include <unordered_set>

namespace CraftingEditorApi {
using Json = nlohmann::json;
constexpr uint32_t kCraftingDeletedFlag = 0x20;
constexpr uint32_t kLocalizedPluginFlag = 0x80;
constexpr uint32_t kArmorTable = 0xadb78;
constexpr uint32_t kSharpeningWheel = 0x88108;
constexpr uint16_t kGetGlobalValue = 74;

bool IsGate(uint32_t globalId, const espm::CombineBrowser& browser,
            espm::CompressedFieldsCache& cache)
{
  const auto g = browser.LookupById(globalId);
  if (!g.rec || g.rec->GetType() != "GLOB") return false;
  const char* editorId = g.rec->GetEditorId(cache);
  return editorId &&
    ProfessionCraftingGateValue(editorId, Json::object()).has_value();
}

// True when every condition of the recipe is "GetGlobalValue <gate> == 1 on
// the subject", so its gates can be edited without losing anything else.
bool GateEditable(const espm::COBJ::Data& data,
                  const espm::LookupResult& lookup,
                  const espm::CombineBrowser& browser,
                  espm::CompressedFieldsCache& cache)
{
  for (const auto& c : data.conditions) {
    if (c.functionIndex != kGetGlobalValue || c.operatorFlag != 0 ||
        c.comparisonValue != 1.f ||
        c.runOnType != espm::CTDA::RunOnTypeFlags::Subject) {
      return false;
    }
    if (!IsGate(lookup.ToGlobalId(c.GetDefaultData().firstParameter), browser,
                cache)) {
      return false;
    }
  }
  return true;
}

uint32_t Integer(const Json& value, uint32_t min, uint32_t max)
{
  if (!value.is_number()) throw std::runtime_error("Crafting integer required");
  const auto number = value.get<double>();
  if (!std::isfinite(number) || number < min || number > max ||
      std::floor(number) != number) {
    throw std::runtime_error("Crafting integer out of range");
  }
  return static_cast<uint32_t>(number);
}

std::string Name(const espm::RecordHeader* record,
                 espm::CompressedFieldsCache& cache)
{
  const char* editorId = record->GetEditorId(cache);
  std::string name = editorId ? editorId : "";
  if (!(record->GetFlags() & kLocalizedPluginFlag)) {
    espm::IterateFields_(
      record,
      [&](const char* field, uint32_t size, const char* data) {
        // A four byte FULL can be a localized string id, not text.
        if (std::memcmp(field, "FULL", 4) == 0 && size > 4 &&
            data[size - 1] == '\0') {
          name.assign(data, size - 1);
        }
      },
      cache);
  }
  return name;
}
}
using namespace CraftingEditorApi;

Napi::Value ScampServer::GetCraftingEditorCatalog(
  const Napi::CallbackInfo& info)
{
  try {
    Json result = { { "rows", Json::array() }, { "choices", Json::array() } };
    auto& browser = partOne->GetEspm().GetBrowser();
    auto& cache = partOne->worldState.GetEspmCache();
    const auto desc = [&](uint32_t id) {
      return FormDesc::FromFormId(id, partOne->worldState.espmFiles).ToString();
    };
    for (const auto* type :
         { "WEAP", "ARMO", "AMMO", "MISC", "INGR", "ALCH", "BOOK", "SLGM",
           "KEYM", "SCRL", "LIGH", "KYWD", "GLOB", "COBJ" }) {
      for (const auto& lookup : browser.GetDistinctRecordsByType(type)) {
        if (!lookup.rec || (lookup.rec->GetFlags() & kCraftingDeletedFlag)) {
          continue;
        }
        const auto id = lookup.ToGlobalId(lookup.rec->GetId());
        const char* editorIdRaw = lookup.rec->GetEditorId(cache);
        const std::string editor = editorIdRaw ? editorIdRaw : "";
        Json row = { { "id", id },
                     { "desc", desc(id) },
                     { "editorId", editor },
                     { "name", Name(lookup.rec, cache) },
                     { "kind", type } };
        if (std::strcmp(type, "COBJ") != 0 && std::strcmp(type, "GLOB") != 0) {
          result["choices"].push_back(row);
          continue;
        }
        if (std::strcmp(type, "COBJ") == 0) {
          const auto data =
            reinterpret_cast<const espm::COBJ*>(lookup.rec)->GetData(cache);
          if (!data.outputObjectFormId || !data.benchKeywordId ||
              data.inputObjects.empty() || data.inputObjects.size() > 32) {
            continue;
          }
          const auto station = lookup.ToGlobalId(data.benchKeywordId);
          if ((station & 0xffffff) == kArmorTable ||
              (station & 0xffffff) == kSharpeningWheel) {
            continue;
          }
          Json inputs = Json::array(), gates = Json::array();
          for (const auto& input : data.inputObjects) {
            inputs.push_back({ { "desc", desc(lookup.ToGlobalId(input.formId)) },
                               { "count", input.count } });
          }
          for (const auto& c : data.conditions) {
            if (c.functionIndex != kGetGlobalValue) continue;
            const auto gid = lookup.ToGlobalId(c.GetDefaultData().firstParameter);
            if (IsGate(gid, browser, cache)) gates.push_back(desc(gid));
          }
          const bool editable = GateEditable(data, lookup, browser, cache);
          const auto product = lookup.ToGlobalId(data.outputObjectFormId);
          row["kind"] = "recipe";
          row["sourceGates"] = gates;
          row["gateEditable"] = editable;
          row["canReplaceNativeConditions"] = true;
          row["productId"] = product;
          const auto productLookup = browser.LookupById(product);
          if (productLookup.rec) row["name"] = Name(productLookup.rec, cache);
          row["original"] = { { "enabled", true },
                              { "inputs", inputs },
                              { "output", desc(product) },
                              { "count", data.outputCount },
                              { "station", desc(station) },
                              { "gates", editable ? gates : Json(nullptr) } };
        } else {
          if (!ProfessionCraftingGateValue(editor, Json::object())) continue;
          row["kind"] = "global";
          row["original"] = { { "mode", "player" } };
        }
        result["rows"].push_back(row);
      }
    }
    return Napi::String::New(
      info.Env(),
      result.dump(-1, ' ', false, Json::error_handler_t::replace));
  } catch (const std::exception& e) {
    throw Napi::Error::New(info.Env(), e.what());
  }
}

Napi::Value ScampServer::SetCraftingEditorOverrides(
  const Napi::CallbackInfo& info)
{
  try {
    const auto source = NapiHelper::ExtractString(info[0], "snapshot");
    if (source.size() > 16 * 1024 * 1024) {
      throw std::runtime_error("Crafting snapshot too large");
    }
    const auto root = Json::parse(source);
    RuntimeCrafting next;
    auto& browser = partOne->GetEspm().GetBrowser();
    auto& cache = partOne->worldState.GetEspmCache();
    const auto record = [&](uint32_t id, const char* type) {
      const auto lookup = browser.LookupById(id);
      if (!lookup.rec || (lookup.rec->GetFlags() & kCraftingDeletedFlag) ||
          (type ? lookup.rec->GetType() != type
                : !espm::utils::IsItem(lookup.rec->GetType()))) {
        throw std::runtime_error("Invalid crafting form or type");
      }
      return lookup;
    };
    const auto& recipes = root.at("recipes");
    if (!recipes.is_array()) throw std::runtime_error("Crafting array missing");
    if (recipes.size() > 10000) {
      throw std::runtime_error("Too many crafting overrides");
    }
    for (const auto& row : recipes) {
      const auto id = Integer(row.at("id"), 1, UINT32_MAX);
      const auto lookup = record(id, "COBJ");
      const auto original =
        reinterpret_cast<const espm::COBJ*>(lookup.rec)->GetData(cache);
      RuntimeCrafting::Recipe value;
      value.enabled = row.at("enabled").get<bool>();
      value.output = Integer(row.at("output"), 1, UINT32_MAX);
      record(value.output, nullptr);
      value.station = Integer(row.at("station"), 1, UINT32_MAX);
      record(value.station, "KYWD");
      value.count = Integer(row.at("count"), 1, 65535);
      const auto& inputs = row.at("inputs");
      if (!inputs.is_array() || inputs.empty() || inputs.size() > 32) {
        throw std::runtime_error("Invalid ingredient count");
      }
      std::unordered_set<uint32_t> seen;
      for (const auto& input : inputs) {
        const auto item = Integer(input.at("id"), 1, UINT32_MAX);
        record(item, nullptr);
        if (!seen.insert(item).second) {
          throw std::runtime_error("Duplicate ingredient");
        }
        value.inputs.push_back({ item, Integer(input.at("count"), 1, 100000) });
      }
      const auto& gates = row.at("gates");
      const bool replaceNativeConditions =
        row.value("replaceNativeConditions", false);
      if (replaceNativeConditions && (!gates.is_array() || gates.empty())) {
        throw std::runtime_error(
          "Replacing recipe conditions requires at least one perk");
      }
      if (!gates.is_null()) {
        if (!replaceNativeConditions &&
            !GateEditable(original, lookup, browser, cache)) {
          throw std::runtime_error("Recipe has protected conditions");
        }
        if (!gates.is_array() || gates.size() > 16) {
          throw std::runtime_error("Invalid recipe gate count");
        }
        value.gates.emplace();
        seen.clear();
        for (const auto& gate : gates) {
          const auto gid = Integer(gate, 1, UINT32_MAX);
          record(gid, "GLOB");
          if (!IsGate(gid, browser, cache) || !seen.insert(gid).second) {
            throw std::runtime_error("Unsupported crafting gate");
          }
          value.gates->push_back(gid);
        }
      }
      if (!next.recipes.emplace(id, std::move(value)).second) {
        throw std::runtime_error("Duplicate recipe");
      }
    }
    next.revision = partOne->worldState.runtimeCrafting.revision + 1;
    partOne->worldState.runtimeCrafting = std::move(next);
    return info.Env().Undefined();
  } catch (const std::exception& e) {
    throw Napi::Error::New(info.Env(), e.what());
  }
}
