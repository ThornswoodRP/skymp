#include "ScriptVariablesHolder.h"

#include "Quests.h"
#include "WorldState.h"
#include "libespm/Property.h"
#include "papyrus-vm/Utils.h"
#include "script_objects/EspmGameObject.h"
#include "script_objects/MpFormGameObject.h"

#include <algorithm>
#include <spdlog/spdlog.h>

ScriptVariablesHolder::ScriptVariablesHolder(
  const std::string& myScriptName_, espm::LookupResult baseRecordWithScripts_,
  espm::LookupResult refrRecordWithScripts_,
  const espm::CombineBrowser* browser_,
  espm::CompressedFieldsCache* compressedFieldsCache_, WorldState* worldState_)
  : baseRecordWithScripts(baseRecordWithScripts_)
  , refrRecordWithScripts(refrRecordWithScripts_)
  , myScriptName(myScriptName_)
  , browser(browser_)
  , compressedFieldsCache(compressedFieldsCache_)
  , worldState(worldState_)
{
}

ScriptVariablesHolder::ScriptVariablesHolder(
  const espm::Script& script, espm::LookupResult owner,
  const espm::CombineBrowser* browser_,
  espm::CompressedFieldsCache* compressedFieldsCache_, WorldState* worldState_)
  : myScriptName(script.scriptName)
  , browser(browser_)
  , compressedFieldsCache(compressedFieldsCache_)
  , worldState(worldState_)
{
  givenScript = Script{ script, [owner](uint32_t rawId) {
                         return owner.ToGlobalId(rawId);
                       } };
}

VarValue* ScriptVariablesHolder::GetVariableByName(const char* name,
                                                   const PexScript& pex)
{
  if (!scriptsCache) {
    scriptsCache = std::make_unique<ScriptsCache>();
  }

  if (!Utils::stricmp(name, "::State")) {
    if (state == VarValue::None()) {
      FillState(pex);
      // THORNSWOOD (Thornswood #8402). The state it was in before a restart.
      if (saved) {
        state = VarValue(saved->state);
      }
    }
    return &state;
  }

  if (tables.empty()) {
    FillTables(pex);
    FillProperties();
    ApplySavedVariables();
  }

  const CIString script(pex.objectTable[0].NameIndex.data());
  size_t from = 0;
  for (size_t i = 0; i < tables.size(); ++i) {
    if (tables[i].script == script) {
      from = i;
      break;
    }
  }
  return Find(name, from);
}

void ScriptVariablesHolder::FillTables(const PexScript& asking)
{
  // Whichever script of the object asks first, the tables start with the
  // object's own.
  if (worldState) {
    auto& vm = worldState->GetPapyrusVm();
    for (auto name = myScriptName; !name.empty();) {
      const auto lazy = vm.GetPexByName(name);
      if (!lazy.fn) {
        break;
      }
      const auto pex = lazy.fn();
      tables.push_back(MakeTable(*pex));
      name = pex->objectTable[0].parentClassName;
    }
  }
  if (tables.empty()) {
    tables.push_back(MakeTable(asking));
  }
}

VarValue* ScriptVariablesHolder::Find(const CIString& name, size_t from)
{
  for (size_t i = from; i < tables.size(); ++i) {
    auto it = tables[i].vars.find(name);
    if (it != tables[i].vars.end()) {
      return &it->second;
    }
  }
  return nullptr;
}

bool ScriptVariablesHolder::IsShadowed(const CIString& name,
                                       size_t table) const
{
  return std::any_of(tables.begin(), tables.begin() + table,
                     [&](const Table& t) { return t.vars.count(name) > 0; });
}

void ScriptVariablesHolder::FillProperties()
{
  auto baseScript =
    givenScript ? givenScript : GetScript(baseRecordWithScripts);
  auto refrScript = GetScript(refrRecordWithScripts);

  for (auto& script : { baseScript, refrScript }) {
    if (script) {
      for (auto& prop : script->script.properties) {
        VarValue out;
        CastProperty(*browser, prop, &out, scriptsCache.get(),
                     script->toGlobalId, worldState);
        CIString fullVarName;
        fullVarName += "::";
        fullVarName += prop.name.data();
        fullVarName += "_var";
        // The record lists a script's own properties and those it inherits
        // under the one script.
        auto declared = Find(fullVarName);
        auto& slot = declared ? *declared : tables[0].vars[fullVarName];
        slot = out;
        if (slot.IsPlayerReference()) {
          playerDefaults.insert(&slot);
        } else {
          playerDefaults.erase(&slot);
        }

        if (spdlog::should_log(spdlog::level::trace)) {
          spdlog::trace(
            "FillProperties for script {}: Adding property {} with value {}",
            script->script.scriptName, fullVarName.data(), out.ToString());
        }
      }
    }
  }
}

ScriptVariablesHolder::Table ScriptVariablesHolder::MakeTable(
  const PexScript& pex)
{
  Table table;
  table.script = pex.objectTable[0].NameIndex.data();
  for (auto& object : pex.objectTable) {
    for (auto& var : object.variables) {
      Object::VarInfo varInfo;
      varInfo = var;
      if ((const char*)varInfo.value == nullptr) {
        varInfo.value =
          VarValue(ActivePexInstance::GetTypeByName(var.typeName));
      }
      table.vars[CIString{ var.name.begin(), var.name.end() }] = varInfo.value;
    }
  }
  return table;
}

void ScriptVariablesHolder::FillState(const PexScript& pex)
{
  // Creating temp variable for save State ActivePexInstance and
  // transition between them
  state = VarValue(pex.objectTable[0].autoStateName.data());
}

std::optional<ScriptVariablesHolder::Script> ScriptVariablesHolder::GetScript(
  const espm::LookupResult& lookupRes)
{
  if (!lookupRes.rec) {
    return std::nullopt;
  }

  espm::ScriptData scriptData;
  lookupRes.rec->GetScriptData(&scriptData, *compressedFieldsCache);
  auto matchingScriptData = std::find_if(
    scriptData.scripts.begin(), scriptData.scripts.end(),
    [&](const espm::Script& script) {
      return !Utils::stricmp(script.scriptName.data(), myScriptName.data());
    });
  if (matchingScriptData != scriptData.scripts.end()) {
    ScriptVariablesHolder::Script result;
    result.script = std::move(*matchingScriptData);
    result.toGlobalId = [lookupRes](uint32_t rawId) {
      return lookupRes.ToGlobalId(rawId);
    };
    return result;
  }
  return std::nullopt;
}

VarValue ScriptVariablesHolder::CastPrimitivePropertyValue(
  const espm::CombineBrowser& br, ScriptsCache& st,
  const espm::Property::Value& propValue, espm::Property::Type type,
  const std::function<uint32_t(uint32_t)>& toGlobalId, WorldState* worldState)
{
  switch (type) {
    case espm::Property::Type::Object: {
      if (!propValue.formId) {
        return VarValue::None();
      }
      auto propValueFormIdGlobal = toGlobalId(propValue.formId);
      spdlog::trace(
        "CastPrimitivePropertyValue {} - Prop to global id {:x} -> {:x}",
        myScriptName, propValue.formId, propValueFormIdGlobal);
      // THORNSWOOD (Thornswood #10229). A reference to Skyrim's player
      // is relative to the running event. Looking it up here put None in
      // the script's shared table, and choosing a person here would keep
      // the first visitor for every later one.
      if (propValueFormIdGlobal == 0x14 && propValue.aliasId < 0 &&
          worldState && FormDesc::FromFormId(propValueFormIdGlobal,
                                            worldState->espmFiles) ==
            FormDesc{ 0x14, "Skyrim.esm" }) {
        return VarValue::PlayerReference();
      }
      // THORNSWOOD (Thornswood #8191). A property can name one of a quest's
      // aliases (aliasId), not the quest; it was read as the quest.
      const uint64_t cacheKey =
        (static_cast<uint64_t>(static_cast<uint16_t>(propValue.aliasId))
         << 32) |
        propValueFormIdGlobal;
      auto& gameObject = st.objectsHolder[cacheKey];
      if (!gameObject) {
        auto lookupResult = br.LookupById(propValueFormIdGlobal);
        if (!lookupResult.rec) {
          spdlog::error(
            "CastPrimitivePropertyValue {} - Record with id {:x} not found",
            myScriptName, propValueFormIdGlobal);
        } else {
          auto type = lookupResult.rec->GetType();
          if (type == espm::QUST::kType && worldState) {
            // The quest's one object (and its aliases), shared by every
            // script, so its stage and its fills are the same for all.
            auto quest = worldState->GetQuests().Get(propValueFormIdGlobal);
            if (quest && propValue.aliasId >= 0) {
              gameObject = quest->GetAlias(propValue.aliasId);
              if (!gameObject) {
                spdlog::error("CastPrimitivePropertyValue {} - {} has no "
                              "alias {}",
                              myScriptName, quest->GetStringID(),
                              propValue.aliasId);
              }
            } else {
              gameObject = quest;
            }
          } else if (type == espm::REFR::kType || type == espm::ACHR::kType) {
            if (worldState) {
              std::stringstream traceStream;
              auto& form = worldState->LookupFormForScript(
                propValueFormIdGlobal, &traceStream);
              if (form != nullptr) {
                gameObject = std::make_shared<MpFormGameObject>(form.get());
                spdlog::trace("CastPrimitivePropertyValue {} - Created {} "
                              "(MpFormGameObject) property with id {:x}",
                              myScriptName, type.ToString(),
                              propValueFormIdGlobal);
              } else {
                spdlog::warn(
                  "CastPrimitivePropertyValue {} - Unable to create {} "
                  "(MpFormGameObject) property with id {:x}, form "
                  "not found in the world. LookupFormById trace:\n{}",
                  myScriptName, type.ToString(), propValueFormIdGlobal,
                  traceStream.str());
              }
            } else {
              spdlog::error(
                "CastPrimitivePropertyValue {} - Unable to create {} "
                "(MpFormGameObject) property with id {:x}, null "
                "WorldState",
                myScriptName, type.ToString(), propValueFormIdGlobal);
            }
          } else {
            gameObject = std::make_shared<EspmGameObject>(lookupResult);
            spdlog::trace("CastPrimitivePropertyValue {} - Created {} "
                          "(EspmGameObject) property with id {:x}",
                          myScriptName, type.ToString(),
                          propValueFormIdGlobal);
          }
        }
      }
      return VarValue(gameObject.get());
    }
    case espm::Property::Type::String: {
      std::string str(propValue.str.data, propValue.str.length);
      return VarValue(str);
    }
    case espm::Property::Type::Int:
      return VarValue(propValue.integer);
    case espm::Property::Type::Float:
      return VarValue(propValue.floatingPoint);
    case espm::Property::Type::Bool:
      return VarValue(propValue.boolean);
    default:
      spdlog::error("Unexpected type in CastPrimitivePropertyValue ({})",
                    static_cast<int>(type));
      return VarValue::None();
  }
}

void ScriptVariablesHolder::CastProperty(
  const espm::CombineBrowser& br, const espm::Property& prop, VarValue* out,
  ScriptsCache* scriptsCache,
  const std::function<uint32_t(uint32_t)>& toGlobalId, WorldState* worldState)
{
  if (prop.type >= espm::Property::Type::ObjectArray &&
      prop.type <= espm::Property::Type::BoolArray) {
    VarValue v(static_cast<uint8_t>(prop.type));
    v.pArray.reset(new std::vector<VarValue>);
    for (auto& entry : prop.array) {
      v.pArray->push_back(CastPrimitivePropertyValue(br, *scriptsCache, entry,
                                                     GetElementType(prop.type),
                                                     toGlobalId, worldState));
    }
    *out = v;
    return;
  }

  *out = CastPrimitivePropertyValue(br, *scriptsCache, prop.value, prop.type,
                                    toGlobalId, worldState);
}

espm::Property::Type ScriptVariablesHolder::GetElementType(
  espm::Property::Type arrayType)
{
  return static_cast<espm::Property::Type>(
    static_cast<std::underlying_type_t<espm::Property::Type>>(arrayType) - 10);
}

// THORNSWOOD (Thornswood #8402). A script's variables and state, saved and
// taken back (SavedScripts.h).
namespace {

// A value as JSON: null for None, {"i"}, {"f"}, {"b"} and {"s"} for the
// plain types, {"player"} for the event player or an explicit None in
// its place, {"form"} for a reference or actor, {"quest"} and {"quest",
// "alias"} for a quest and its alias, {"record"} for any other form of the
// plugins, and {"array", "items"} for an array. Forms by descriptor, so a
// load order change does not move them. Nothing, and false in *kept, for an
// object of a kind not saved.
nlohmann::json EncodeScriptValue(const VarValue& value, WorldState* worldState,
                                 bool* kept)
{
  if (value.IsPlayerReference()) {
    return { { "player", true } };
  }
  const auto type = value.GetType();
  if (type >= VarValue::_ArraysStart && type < VarValue::_ArraysEnd) {
    nlohmann::json items = nullptr;
    if (value.pArray) {
      items = nlohmann::json::array();
      for (auto& item : *value.pArray) {
        items.push_back(EncodeScriptValue(item, worldState, kept));
      }
    }
    return { { "array", type }, { "items", items } };
  }
  switch (type) {
    case VarValue::kType_Integer:
      return { { "i", static_cast<int32_t>(value) } };
    case VarValue::kType_Float:
      return { { "f", static_cast<double>(value) } };
    case VarValue::kType_Bool:
      return { { "b", static_cast<bool>(value) } };
    case VarValue::kType_String: {
      auto text = static_cast<const char*>(value);
      return { { "s", text ? text : "" } };
    }
    case VarValue::kType_Object:
      break;
    default:
      *kept = false;
      return nullptr;
  }

  auto object = static_cast<IGameObject*>(value);
  if (!object) {
    return nullptr;
  }
  const auto& espmFiles = worldState->espmFiles;
  if (auto alias = dynamic_cast<AliasGameObject*>(object)) {
    return { { "quest",
               FormDesc::FromFormId(alias->GetQuest()->GetFormId(), espmFiles)
                 .ToString() },
             { "alias", alias->GetId() } };
  }
  if (auto quest = dynamic_cast<QuestGameObject*>(object)) {
    return {
      { "quest",
        FormDesc::FromFormId(quest->GetFormId(), espmFiles).ToString() }
    };
  }
  if (auto form = dynamic_cast<MpFormGameObject*>(object)) {
    if (form->GetFormPtr()) {
      return { { "form",
                 FormDesc::FromFormId(form->GetFormPtr()->GetFormId(),
                                      espmFiles)
                   .ToString() } };
    }
    return nullptr;
  }
  if (auto record = dynamic_cast<EspmGameObject*>(object)) {
    if (record->record.rec) {
      const auto id = record->record.ToGlobalId(record->record.rec->GetId());
      return { { "record", FormDesc::FromFormId(id, espmFiles).ToString() } };
    }
    return nullptr;
  }
  // An active magic effect, which ends, or another object only the running
  // server has.
  *kept = false;
  return nullptr;
}

// The value a saved one names, or nullopt with *whyNot when it can't be
// taken back.
std::optional<VarValue> DecodeScriptValue(
  const nlohmann::json& j, WorldState* worldState,
  std::vector<std::shared_ptr<IGameObject>>& owned, std::string* whyNot)
{
  if (j.is_null()) {
    return VarValue::None();
  }
  if (!j.is_object()) {
    *whyNot = "it is not a saved value";
    return std::nullopt;
  }
  if (j.contains("array")) {
    VarValue res(j["array"].get<uint8_t>());
    if (j["items"].is_null()) {
      return res;
    }
    res.pArray = std::make_shared<std::vector<VarValue>>();
    for (auto& item : j["items"]) {
      auto element = DecodeScriptValue(item, worldState, owned, whyNot);
      if (!element) {
        return std::nullopt;
      }
      res.pArray->push_back(*element);
    }
    return res;
  }
  if (j.contains("i")) {
    return VarValue(j["i"].get<int32_t>());
  }
  if (j.contains("f")) {
    return VarValue(j["f"].get<double>());
  }
  if (j.contains("b")) {
    return VarValue(j["b"].get<bool>());
  }
  if (j.contains("s")) {
    return VarValue(j["s"].get<std::string>());
  }

  const auto& espmFiles = worldState->espmFiles;
  if (j.contains("quest")) {
    const auto desc = j["quest"].get<std::string>();
    auto quest = worldState->GetQuests().Get(
      FormDesc::FromString(desc).ToFormId(espmFiles));
    if (!quest) {
      *whyNot = "quest " + desc + " is not in the loaded plugins";
      return std::nullopt;
    }
    if (!j.contains("alias")) {
      return VarValue(static_cast<IGameObject*>(quest.get()));
    }
    auto alias = quest->GetAlias(j["alias"].get<int32_t>());
    if (!alias) {
      *whyNot = desc + " has no alias " + j["alias"].dump();
      return std::nullopt;
    }
    return VarValue(static_cast<IGameObject*>(alias.get()));
  }
  if (j.contains("player") && j["player"].is_boolean()) {
    return j["player"].get<bool>() ? VarValue::PlayerReference()
                                   : VarValue::None();
  }
  if (j.contains("form")) {
    const auto desc = j["form"].get<std::string>();
    auto& form = worldState->LookupFormById(
      FormDesc::FromString(desc).ToFormId(espmFiles));
    if (!form) {
      *whyNot = "form " + desc + " is not in the world";
      return std::nullopt;
    }
    return VarValue(form->ToGameObject().get());
  }
  if (j.contains("record")) {
    const auto desc = j["record"].get<std::string>();
    auto lookup = worldState->GetEspm().GetBrowser().LookupById(
      FormDesc::FromString(desc).ToFormId(espmFiles));
    if (!lookup.rec) {
      *whyNot = "record " + desc + " is not in the loaded plugins";
      return std::nullopt;
    }
    auto object = std::make_shared<EspmGameObject>(lookup);
    owned.push_back(object);
    return VarValue(static_cast<IGameObject*>(object.get()));
  }
  *whyNot = "it is not a saved value";
  return std::nullopt;
}

}

void ScriptVariablesHolder::SetSaved(const SavedScript& saved_)
{
  if (!tables.empty() || state != VarValue::None()) {
    throw std::runtime_error("ScriptVariablesHolder::SetSaved - " +
                             myScriptName + " has run already");
  }
  saved = saved_;
}

void ScriptVariablesHolder::ApplySavedVariables()
{
  if (!saved) {
    return;
  }
  for (auto& [name, text] : saved->variables) {
    // GetSaved's "name@script", or the name alone.
    const auto at = name.find('@');
    const CIString variable(name.substr(0, at).data());
    VarValue* current = nullptr;
    if (at == std::string::npos) {
      current = Find(variable);
    } else {
      const CIString script(name.substr(at + 1).data());
      for (auto& table : tables) {
        auto it = table.vars.find(variable);
        if (table.script == script && it != table.vars.end()) {
          current = &it->second;
        }
      }
    }
    if (!current) {
      spdlog::info("{}: saved variable {} is not the script's any more, it is "
                   "not taken back",
                   myScriptName, name);
      continue;
    }
    // THORNSWOOD (Thornswood #10229). Preserve the distinction between
    // a property still pointing at the player and an explicit None. Older
    // saves contain a null for the failed lookup of Skyrim's player.
    if (current->IsPlayerReference() && text == "null") {
      continue;
    }
    const auto parsed = nlohmann::json::parse(text, nullptr, false);
    std::string whyNot;
    auto value = parsed.is_discarded()
      ? std::nullopt
      : DecodeScriptValue(parsed, worldState, restoredObjects, &whyNot);
    if (parsed.is_discarded()) {
      whyNot = "it is not JSON";
    }
    if (!value) {
      spdlog::warn("{}: saved variable {} is not taken back, {}: {}",
                   myScriptName, name, whyNot, text);
      continue;
    }
    // A value fits only a variable of its own type; None is an object's.
    if (value->GetType() != current->GetType()) {
      spdlog::warn("{}: saved variable {} has another type now, it is not "
                   "taken back: {}",
                   myScriptName, name, text);
      continue;
    }
    *current = *value;
  }
}

std::optional<SavedScript> ScriptVariablesHolder::GetSaved() const
{
  if (tables.empty() && state == VarValue::None()) {
    return saved;
  }
  SavedScript res;
  res.name = myScriptName;
  if (state != VarValue::None()) {
    auto text = static_cast<const char*>(state);
    res.state = text ? text : "";
  } else if (saved) {
    res.state = saved->state;
  }
  for (size_t i = 0; i < tables.size(); ++i) {
    for (auto& [name, value] : tables[i].vars) {
      std::string variableName(name.begin(), name.end());
      // A name that a script before this one has too is said with its script.
      if (IsShadowed(name, i)) {
        variableName += '@';
        variableName.append(tables[i].script.begin(), tables[i].script.end());
      }
      bool kept = true;
      auto j = EncodeScriptValue(value, worldState, &kept);
      if (j.is_null() && playerDefaults.count(&value)) {
        j = { { "player", false } };
      }
      if (!kept && toldNotKept.insert(variableName).second) {
        spdlog::warn("{}: variable {} holds {}, which is not saved, and is "
                     "None after a restart",
                     myScriptName, variableName, value.ToString());
      }
      res.variables.emplace_back(std::move(variableName), j.dump());
    }
  }
  std::sort(res.variables.begin(), res.variables.end());
  if (tables.empty() && saved) {
    res.variables = saved->variables;
  }
  return res;
}

SavedScripts GetSavedScripts(
  const std::vector<std::shared_ptr<ActivePexInstance>>& instances,
  const std::optional<SavedScripts>& earlier, int64_t updateDue)
{
  SavedScripts res;
  res.updateDue = updateDue;
  // Names as the records write them, told apart as the game does, without
  // case.
  std::set<CIString> attached;
  for (auto& instance : instances) {
    auto holder = std::dynamic_pointer_cast<ScriptVariablesHolder>(
      instance->GetVariablesHolder());
    if (!holder) {
      continue;
    }
    const auto& name = holder->GetScriptName();
    attached.insert(CIString{ name.begin(), name.end() });
    if (auto script = holder->GetSaved()) {
      res.scripts.push_back(std::move(*script));
    }
  }
  if (earlier) {
    for (auto& script : earlier->scripts) {
      if (!attached.count(
            CIString{ script.name.begin(), script.name.end() })) {
        res.scripts.push_back(script);
      }
    }
  }
  std::sort(res.scripts.begin(), res.scripts.end(),
            [](auto& a, auto& b) { return a.name < b.name; });
  return res;
}

void SetSavedScripts(
  const std::vector<std::shared_ptr<ActivePexInstance>>& instances,
  const SavedScripts& saved)
{
  for (auto& instance : instances) {
    auto holder = std::dynamic_pointer_cast<ScriptVariablesHolder>(
      instance->GetVariablesHolder());
    if (!holder) {
      continue;
    }
    if (auto script = saved.Find(holder->GetScriptName())) {
      holder->SetSaved(*script);
    }
  }
}
