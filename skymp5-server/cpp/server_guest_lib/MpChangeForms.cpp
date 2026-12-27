#include "MpChangeForms.h"
#include "JsonUtils.h"
#include "archives/JsonInputArchive.h"
#include "archives/JsonOutputArchive.h"
#include <algorithm>
#include <cctype>
#include <spdlog/spdlog.h>

namespace {
std::vector<std::string> ToStringArray(const std::vector<FormDesc>& formDescs)
{
  std::vector<std::string> res(formDescs.size());
  std::transform(formDescs.begin(), formDescs.end(), res.begin(),
                 [](const FormDesc& v) { return v.ToString(); });
  return res;
}

std::vector<FormDesc> ToFormDescsArray(const std::vector<std::string>& strings)
{
  std::vector<FormDesc> res(strings.size());
  std::transform(strings.begin(), strings.end(), res.begin(),
                 [](const std::string& v) { return FormDesc::FromString(v); });
  return res;
}
}

nlohmann::json MpChangeForm::PickupExtraToJson(
  const std::optional<Inventory::ExtraData>& extra)
{
  if (!extra) {
    return nullptr;
  }
  JsonOutputArchive ar;
  const_cast<Inventory::ExtraData&>(*extra).Serialize(ar);
  return std::move(ar.j);
}

nlohmann::json MpChangeForm::ToJson(const MpChangeForm& changeForm)
{
  auto res = nlohmann::json::object();
  res["recType"] = static_cast<int>(changeForm.recType);
  res["formDesc"] = changeForm.formDesc.ToString();
  res["baseDesc"] = changeForm.baseDesc.ToString();
  res["position"] = { changeForm.position[0], changeForm.position[1],
                      changeForm.position[2] };
  res["angle"] = { changeForm.angle[0], changeForm.angle[1],
                   changeForm.angle[2] };
  res["worldOrCellDesc"] = changeForm.worldOrCellDesc.ToString();
  res["inv"] = changeForm.inv.ToJson();
  res["isHarvested"] = changeForm.isHarvested;
  res["isOpen"] = changeForm.isOpen;
  res["baseContainerAdded"] = changeForm.baseContainerAdded;
  res["nextRelootDatetime"] = changeForm.nextRelootDatetime;
  res["isDisabled"] = changeForm.isDisabled;
  res["profileId"] = changeForm.profileId;
  res["isDeleted"] = changeForm.isDeleted;
  res["count"] = changeForm.count;
  res["isRaceMenuOpen"] = changeForm.isRaceMenuOpen;
  res["dynamicFields"] = changeForm.dynamicFields.GetAsJson();

  if (changeForm.appearanceDump.empty()) {
    res["appearanceDump"] = nullptr;
  } else {
    res["appearanceDump"] = nlohmann::json::parse(changeForm.appearanceDump);
  }

  res["equipmentDump"] = changeForm.equipment.ToJson();

  res["learnedSpells"] = changeForm.learnedSpells.GetLearnedSpells();

  // Written only when there is one, so a save that never disenchanted reads
  // as it did before (Thornswood #4579).
  if (!changeForm.learnedEnchantments.empty()) {
    res["learnedEnchantments"] = std::vector<uint32_t>(
      changeForm.learnedEnchantments.begin(),
      changeForm.learnedEnchantments.end());
  }

  res["healthPercentage"] = changeForm.actorValues.healthPercentage;
  res["magickaPercentage"] = changeForm.actorValues.magickaPercentage;
  res["staminaPercentage"] = changeForm.actorValues.staminaPercentage;

  res["healthRespawnPercentage"] = changeForm.healthRespawnPercentage;
  res["magickaRespawnPercentage"] = changeForm.magickaRespawnPercentage;
  res["staminaRespawnPercentage"] = changeForm.staminaRespawnPercentage;

  res["isDead"] = changeForm.isDead;

  res["consoleCommandsAllowed"] = changeForm.consoleCommandsAllowed;

  res["spawnPoint_pos"] = { changeForm.spawnPoint.pos[0],
                            changeForm.spawnPoint.pos[1],
                            changeForm.spawnPoint.pos[2] };
  res["spawnPoint_rot"] = { changeForm.spawnPoint.rot[0],
                            changeForm.spawnPoint.rot[1],
                            changeForm.spawnPoint.rot[2] };
  res["spawnPoint_cellOrWorldDesc"] =
    changeForm.spawnPoint.cellOrWorldDesc.ToString();

  res["spawnDelay"] = changeForm.spawnDelay;
  res["effects"] = changeForm.activeMagicEffects.ToJson();

  if (!changeForm.templateChain.empty()) {
    res["templateChain"] = ToStringArray(changeForm.templateChain);
  }

  // THORNSWOOD (Thornswood #8994). Left out until 27 Dec 2026, as script
  // variables were until 20 Dec. From then on a pulled lever, a turned pillar
  // and an open gate kept in their scripts what they had done, while every
  // game drew them as the plugin places them after a restart. An actor's
  // animation is about where it stands now, and is not kept.
  if (changeForm.recType == MpChangeForm::REFR &&
      changeForm.lastAnimation.has_value()) {
    res["lastAnimation"] = *changeForm.lastAnimation;
  }
  if (changeForm.switchedByScript) {
    res["switchedByScript"] = true;
  }

  if (changeForm.setNodeTextureSet.has_value()) {
    res["setNodeTextureSet"] = *changeForm.setNodeTextureSet;
  }

  if (changeForm.setNodeScale.has_value()) {
    res["setNodeScale"] = *changeForm.setNodeScale;
  }

  if (changeForm.displayName.has_value()) {
    res["displayName"] = *changeForm.displayName;
  }

  if (changeForm.pickupExtra.has_value()) {
    res["pickupExtra"] = PickupExtraToJson(changeForm.pickupExtra);
  }

  if (changeForm.deleteDatetime) {
    res["deleteDatetime"] = changeForm.deleteDatetime;
  }

  if (changeForm.droppedBy) {
    res["droppedBy"] = changeForm.droppedBy;
  }

  if (changeForm.owner.has_value()) {
    res["owner"] = *changeForm.owner;
  }

  if (changeForm.destructionDamage > 0.f) {
    res["destructionDamage"] = changeForm.destructionDamage;
  }

  // Written only when the server changed the lock (Thornswood #9062).
  if (changeForm.isLocked.has_value()) {
    res["isLocked"] = *changeForm.isLocked;
  }
  if (changeForm.lockLevel.has_value()) {
    res["lockLevel"] = *changeForm.lockLevel;
  }
  if (changeForm.lockLatch) {
    res["lockLatch"] = true;
  }

  if (changeForm.factions.has_value()) {
    auto factionsJson = nlohmann::json::array();
    for (int i = 0; i < static_cast<int>(changeForm.factions.value().size());
         ++i) {
      nlohmann::json obj = {
        { "formDesc", changeForm.factions.value()[i].formDesc.ToString() },
        { "rank", (uint32_t)changeForm.factions.value()[i].rank }
      };
      factionsJson.push_back(obj);
    }
    res["factions"] = { { "entries", factionsJson } };
  }

  // THORNSWOOD (Thornswood #8377). Quest.h.
  if (changeForm.quest.has_value()) {
    const auto& quest = *changeForm.quest;
    auto aliases = nlohmann::json::array();
    for (const auto& [aliasId, filledBy] : quest.aliasFills) {
      aliases.push_back(
        { { "id", aliasId }, { "formDesc", filledBy.ToString() } });
    }
    res["quest"] = {
      { "running", quest.running },
      { "completed", quest.completed },
      { "currentStage", quest.currentStage },
      { "stagesDone", quest.stagesDone },
      { "aliasFills", aliases }
    };
    // THORNSWOOD (Thornswood #8402). SavedScripts.h.
    if (quest.scripts.has_value()) {
      res["quest"]["scripts"] = SavedScriptsToJson(*quest.scripts);
    }
    if (!quest.aliasScripts.empty()) {
      auto aliasScripts = nlohmann::json::array();
      for (const auto& [aliasId, saved] : quest.aliasScripts) {
        aliasScripts.push_back(
          { { "id", aliasId }, { "scripts", SavedScriptsToJson(saved) } });
      }
      res["quest"]["aliasScripts"] = aliasScripts;
    }
  }

  // THORNSWOOD (Thornswood #8402). SavedScripts.h.
  if (changeForm.scripts.has_value()) {
    res["scripts"] = SavedScriptsToJson(*changeForm.scripts);
  }

  return res;
}

MpChangeForm MpChangeForm::JsonToChangeForm(simdjson::dom::element& element)
{
  static const JsonPointer recType("recType");
  static const JsonPointer formDesc("formDesc");
  static const JsonPointer baseDesc("baseDesc");
  static const JsonPointer position("position");
  static const JsonPointer angle("angle");
  static const JsonPointer worldOrCellDesc("worldOrCellDesc");
  static const JsonPointer inv("inv");
  static const JsonPointer isHarvested("isHarvested");
  static const JsonPointer isOpen("isOpen");
  static const JsonPointer baseContainerAdded("baseContainerAdded");
  static const JsonPointer nextRelootDatetime("nextRelootDatetime");
  static const JsonPointer isDisabled("isDisabled");
  static const JsonPointer profileId("profileId");
  static const JsonPointer isDeleted("isDeleted");
  static const JsonPointer count("count");
  static const JsonPointer isRaceMenuOpen("isRaceMenuOpen");
  static const JsonPointer appearanceDump("appearanceDump");
  static const JsonPointer equipmentDump("equipmentDump");
  static const JsonPointer learnedSpells("learnedSpells");
  static const JsonPointer learnedEnchantments("learnedEnchantments");
  static const JsonPointer dynamicFields("dynamicFields");
  static const JsonPointer healthPercentage("healthPercentage");
  static const JsonPointer magickaPercentage("magickaPercentage");
  static const JsonPointer staminaPercentage("staminaPercentage");
  static const JsonPointer isDead("isDead");
  static const JsonPointer consoleCommandsAllowed("consoleCommandsAllowed");
  static const JsonPointer spawnPointPos("spawnPoint_pos");
  static const JsonPointer spawnPointRot("spawnPoint_rot");
  static const JsonPointer spawnPointCellOrWorldDesc(
    "spawnPoint_cellOrWorldDesc");
  static const JsonPointer spawnDelay("spawnDelay");
  static const JsonPointer effects("effects");
  static const JsonPointer templateChain("templateChain");
  static const JsonPointer lastAnimation("lastAnimation");
  static const JsonPointer switchedByScript("switchedByScript");
  static const JsonPointer setNodeTextureSet("setNodeTextureSet");
  static const JsonPointer setNodeScale("setNodeScale");
  static const JsonPointer displayName("displayName");
  static const JsonPointer factions("factions");
  static const JsonPointer healthRespawnPercentage("healthRespawnPercentage");
  static const JsonPointer magickaRespawnPercentage(
    "magickaRespawnPercentage");
  static const JsonPointer staminaRespawnPercentage(
    "staminaRespawnPercentage");
  static const JsonPointer pickupExtra("pickupExtra");
  static const JsonPointer deleteDatetime("deleteDatetime");
  static const JsonPointer droppedBy("droppedBy");
  static const JsonPointer owner("owner");
  static const JsonPointer destructionDamage("destructionDamage");
  static const JsonPointer isLocked("isLocked");
  static const JsonPointer lockLevel("lockLevel");
  static const JsonPointer lockLatch("lockLatch");
  static const JsonPointer quest("quest");

  MpChangeForm res;
  ReadEx(element, recType, &res.recType);

  const char* tmp;
  simdjson::dom::element jTmp;

  ReadEx(element, formDesc, &tmp);
  res.formDesc = FormDesc::FromString(tmp);

  ReadEx(element, baseDesc, &tmp);
  res.baseDesc = FormDesc::FromString(tmp);

  ReadEx(element, position, &jTmp);
  for (int i = 0; i < 3; ++i) {
    ReadEx(jTmp, i, &res.position[i]);
  }

  ReadEx(element, angle, &jTmp);
  for (int i = 0; i < 3; ++i) {
    ReadEx(jTmp, i, &res.angle[i]);
  }

  ReadEx(element, worldOrCellDesc, &tmp);
  res.worldOrCellDesc = FormDesc::FromString(tmp);

  ReadEx(element, inv, &jTmp);
  res.inv = Inventory::FromJson(jTmp);

  ReadEx(element, isHarvested, &res.isHarvested);
  ReadEx(element, isOpen, &res.isOpen);
  ReadEx(element, baseContainerAdded, &res.baseContainerAdded);
  ReadEx(element, nextRelootDatetime, &res.nextRelootDatetime);
  ReadEx(element, isDisabled, &res.isDisabled);
  ReadEx(element, profileId, &res.profileId);

  if (element.at_pointer(isDeleted.GetData()).error() ==
      simdjson::error_code::SUCCESS) {
    ReadEx(element, isDeleted, &res.isDeleted);
  }

  if (element.at_pointer(count.GetData()).error() ==
      simdjson::error_code::SUCCESS) {
    ReadEx(element, count, &res.count);
  }

  ReadEx(element, isRaceMenuOpen, &res.isRaceMenuOpen);

  ReadEx(element, appearanceDump, &jTmp);
  res.appearanceDump = simdjson::minify(jTmp);
  if (res.appearanceDump == "null") {
    res.appearanceDump.clear();
  }

  ReadEx(element, equipmentDump, &jTmp);
  std::string eqDump = simdjson::minify(jTmp);
  if (eqDump == "null") {
    eqDump.clear();
  } else {
    auto equipment = nlohmann::json::parse(eqDump);
    if (!equipment.contains("numChanges")) {
      equipment["numChanges"] = 0;
      eqDump = equipment.dump();
      spdlog::info("MpChangeForm::JsonToChangeForm {} - Missing 'numChanges' "
                   "key, setting to 0",
                   res.formDesc.ToString());
    }
  }

  if (eqDump.size() > 0) {
    res.equipment = Equipment::FromJson(nlohmann::json::parse(eqDump));
  } else {
    res.equipment = Equipment();
  }

  if (element.at_pointer(learnedSpells.GetData()).error() ==
      simdjson::error_code::SUCCESS) {

    std::vector<LearnedSpells::Data::key_type> learnedSpellsData;

    ReadVector(element, learnedSpells, &learnedSpellsData);

    for (const auto spellId : learnedSpellsData) {
      res.learnedSpells.LearnSpell(spellId);
    }
  }

  if (element.at_pointer(learnedEnchantments.GetData()).error() ==
      simdjson::error_code::SUCCESS) {
    std::vector<uint32_t> learnedEnchantmentsData;
    ReadVector(element, learnedEnchantments, &learnedEnchantmentsData);
    res.learnedEnchantments.insert(learnedEnchantmentsData.begin(),
                                   learnedEnchantmentsData.end());
  }

  ReadEx(element, healthPercentage, &res.actorValues.healthPercentage);
  ReadEx(element, magickaPercentage, &res.actorValues.magickaPercentage);
  ReadEx(element, staminaPercentage, &res.actorValues.staminaPercentage);

  if (element.at_pointer(healthRespawnPercentage.GetData()).error() ==
      simdjson::error_code::SUCCESS) {
    ReadEx(element, healthRespawnPercentage, &res.healthRespawnPercentage);
  }

  if (element.at_pointer(magickaRespawnPercentage.GetData()).error() ==
      simdjson::error_code::SUCCESS) {
    ReadEx(element, magickaRespawnPercentage, &res.magickaRespawnPercentage);
  }

  if (element.at_pointer(staminaRespawnPercentage.GetData()).error() ==
      simdjson::error_code::SUCCESS) {
    ReadEx(element, staminaRespawnPercentage, &res.staminaRespawnPercentage);
  }

  ReadEx(element, isDead, &res.isDead);

  if (element.at_pointer(consoleCommandsAllowed.GetData()).error() ==
      simdjson::error_code::SUCCESS) {
    ReadEx(element, consoleCommandsAllowed, &res.consoleCommandsAllowed);
  }

  simdjson::dom::element jDynamicFields;
  ReadEx(element, dynamicFields, &jDynamicFields);
  res.dynamicFields = DynamicFields::FromJson(nlohmann::json::parse(
    static_cast<std::string>(simdjson::minify(jDynamicFields))));

  ReadEx(element, spawnPointPos, &jTmp);
  for (int i = 0; i < 3; ++i) {
    ReadEx(jTmp, i, &res.spawnPoint.pos[i]);
  }

  ReadEx(element, spawnPointRot, &jTmp);
  for (int i = 0; i < 3; ++i) {
    ReadEx(jTmp, i, &res.spawnPoint.rot[i]);
  }

  ReadEx(element, spawnPointCellOrWorldDesc, &tmp);
  res.spawnPoint.cellOrWorldDesc = FormDesc::FromString(tmp);

  ReadEx(element, spawnDelay, &res.spawnDelay);

  if (element.at_pointer(effects.GetData()).error() ==
      simdjson::error_code::SUCCESS) {
    ReadEx(element, effects, &jTmp);
    res.activeMagicEffects = ActiveMagicEffectsMap::FromJson(jTmp);
  }

  if (element.at_pointer(templateChain.GetData()).error() ==
      simdjson::error_code::SUCCESS) {
    std::vector<std::string> data;
    ReadVector(element, templateChain, &data);
    res.templateChain = ToFormDescsArray(data);
  }

  if (element.at_pointer(lastAnimation.GetData()).error() ==
      simdjson::error_code::SUCCESS) {
    const char* tmp;
    ReadEx(element, lastAnimation, &tmp);
    res.lastAnimation = tmp;
  }

  if (element.at_pointer(switchedByScript.GetData()).error() ==
      simdjson::error_code::SUCCESS) {
    ReadEx(element, switchedByScript, &res.switchedByScript);
  }

  if (element.at_pointer(setNodeTextureSet.GetData()).error() ==
      simdjson::error_code::SUCCESS) {
    simdjson::dom::element data;
    ReadEx(element, setNodeTextureSet, &data);

    if (res.setNodeTextureSet == std::nullopt) {
      res.setNodeTextureSet = std::map<std::string, std::string>();
    }

    for (auto [key, value] : data.get_object()) {
      std::string keyStr = key.data();
      std::string valueStr = value.get_string().value().data();
      res.setNodeTextureSet->emplace(keyStr, valueStr);
    }
  }

  if (element.at_pointer(setNodeScale.GetData()).error() ==
      simdjson::error_code::SUCCESS) {
    simdjson::dom::element data;
    ReadEx(element, setNodeScale, &data);

    if (res.setNodeScale == std::nullopt) {
      res.setNodeScale = std::map<std::string, float>();
    }

    for (auto [key, value] : data.get_object()) {
      std::string keyStr = key.data();
      float valueFloat = static_cast<float>(value.get_double().value());
      res.setNodeScale->emplace(keyStr, valueFloat);
    }
  }

  if (element.at_pointer(displayName.GetData()).error() ==
      simdjson::error_code::SUCCESS) {
    const char* tmp;
    ReadEx(element, displayName, &tmp);
    res.displayName = tmp;
  }

  if (element.at_pointer(factions.GetData()).error() ==
      simdjson::error_code::SUCCESS) {
    ReadEx(element, factions, &jTmp);
    static const JsonPointer entries("entries");

    std::vector<simdjson::dom::element> parsedEntries;
    ReadVector(jTmp, entries, &parsedEntries);

    std::vector<Faction> factions = std::vector<Faction>(parsedEntries.size());

    for (size_t i = 0; i != parsedEntries.size(); ++i) {
      auto& jEntry = parsedEntries[i];

      static JsonPointer rank("rank");
      Faction fact = Faction();
      const char* tmp;
      ReadEx(jEntry, formDesc, &tmp);
      fact.formDesc = FormDesc::FromString(tmp);

      uint32_t rankTemp = 0;
      ReadEx(jEntry, rank, &rankTemp);
      fact.rank = rankTemp;

      factions[i] = fact;
    }

    res.factions = factions;
  }

  if (element.at_pointer(pickupExtra.GetData()).error() ==
      simdjson::error_code::SUCCESS) {
    ReadEx(element, pickupExtra, &jTmp);
    nlohmann::json j =
      nlohmann::json::parse(static_cast<std::string>(simdjson::minify(jTmp)));
    if (j.is_object()) {
      Inventory::ExtraData extra;
      JsonInputArchive ar(j);
      extra.Serialize(ar);
      res.pickupExtra = extra;
    }
  }

  if (element.at_pointer(deleteDatetime.GetData()).error() ==
      simdjson::error_code::SUCCESS) {
    ReadEx(element, deleteDatetime, &res.deleteDatetime);
  }

  if (element.at_pointer(droppedBy.GetData()).error() ==
      simdjson::error_code::SUCCESS) {
    ReadEx(element, droppedBy, &res.droppedBy);
  }

  if (element.at_pointer(owner.GetData()).error() ==
      simdjson::error_code::SUCCESS) {
    uint32_t ownerId = 0;
    ReadEx(element, owner, &ownerId);
    res.owner = ownerId;
  }

  if (element.at_pointer(destructionDamage.GetData()).error() ==
      simdjson::error_code::SUCCESS) {
    ReadEx(element, destructionDamage, &res.destructionDamage);
  }

  if (element.at_pointer(isLocked.GetData()).error() ==
      simdjson::error_code::SUCCESS) {
    bool locked = false;
    ReadEx(element, isLocked, &locked);
    res.isLocked = locked;
  }

  if (element.at_pointer(lockLevel.GetData()).error() ==
      simdjson::error_code::SUCCESS) {
    int32_t level = 0;
    ReadEx(element, lockLevel, &level);
    res.lockLevel = level;
  }

  if (element.at_pointer(lockLatch.GetData()).error() ==
      simdjson::error_code::SUCCESS) {
    ReadEx(element, lockLatch, &res.lockLatch);
  }

  if (element.at_pointer(quest.GetData()).error() ==
      simdjson::error_code::SUCCESS) {
    static const JsonPointer running("running");
    static const JsonPointer completed("completed");
    static const JsonPointer currentStage("currentStage");
    static const JsonPointer stagesDone("stagesDone");
    static const JsonPointer aliasFills("aliasFills");
    static const JsonPointer id("id");

    simdjson::dom::element jQuest;
    ReadEx(element, quest, &jQuest);
    QuestState state;
    ReadEx(jQuest, running, &state.running);
    ReadEx(jQuest, completed, &state.completed);
    ReadEx(jQuest, currentStage, &state.currentStage);

    ReadVector(jQuest, stagesDone, &state.stagesDone);

    std::vector<simdjson::dom::element> fills;
    ReadVector(jQuest, aliasFills, &fills);
    for (auto& jFill : fills) {
      int32_t aliasId = 0;
      ReadEx(jFill, id, &aliasId);
      const char* filledBy = nullptr;
      ReadEx(jFill, formDesc, &filledBy);
      state.aliasFills.emplace_back(aliasId, FormDesc::FromString(filledBy));
    }

    // THORNSWOOD (Thornswood #8402). SavedScripts.h.
    static const JsonPointer scripts("scripts");
    static const JsonPointer aliasScripts("aliasScripts");
    if (jQuest.at_pointer(scripts.GetData()).error() ==
        simdjson::error_code::SUCCESS) {
      simdjson::dom::element jScripts;
      ReadEx(jQuest, scripts, &jScripts);
      state.scripts = SavedScriptsFromJson(jScripts);
    }
    if (jQuest.at_pointer(aliasScripts.GetData()).error() ==
        simdjson::error_code::SUCCESS) {
      std::vector<simdjson::dom::element> entries;
      ReadVector(jQuest, aliasScripts, &entries);
      for (auto& jEntry : entries) {
        int32_t aliasId = 0;
        ReadEx(jEntry, id, &aliasId);
        simdjson::dom::element jScripts;
        ReadEx(jEntry, scripts, &jScripts);
        state.aliasScripts.emplace_back(aliasId,
                                        SavedScriptsFromJson(jScripts));
      }
    }
    res.quest = std::move(state);
  }

  // THORNSWOOD (Thornswood #8402). SavedScripts.h.
  static const JsonPointer scripts("scripts");
  if (element.at_pointer(scripts.GetData()).error() ==
      simdjson::error_code::SUCCESS) {
    simdjson::dom::element jScripts;
    ReadEx(element, scripts, &jScripts);
    res.scripts = SavedScriptsFromJson(jScripts);
  }

  return res;
}

const SavedScript* SavedScripts::Find(const std::string& name) const
{
  // Script names are told apart without case, as the game does.
  auto same = [](const std::string& a, const std::string& b) {
    return a.size() == b.size() &&
      std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) {
             return std::tolower(static_cast<unsigned char>(x)) ==
               std::tolower(static_cast<unsigned char>(y));
           });
  };
  for (auto& script : scripts) {
    if (same(script.name, name)) {
      return &script;
    }
  }
  return nullptr;
}

nlohmann::json SavedScriptsToJson(const SavedScripts& saved)
{
  auto list = nlohmann::json::array();
  for (auto& script : saved.scripts) {
    auto variables = nlohmann::json::array();
    for (auto& [name, value] : script.variables) {
      variables.push_back({ { "name", name }, { "value", value } });
    }
    list.push_back({ { "name", script.name },
                     { "state", script.state },
                     { "variables", variables } });
  }
  nlohmann::json res = { { "list", list } };
  if (saved.updateDue) {
    res["updateDue"] = saved.updateDue;
  }
  if (saved.updateInterval) {
    res["updateInterval"] = saved.updateInterval;
  }
  return res;
}

SavedScripts SavedScriptsFromJson(const simdjson::dom::element& element)
{
  static const JsonPointer list("list");
  static const JsonPointer updateDue("updateDue");
  static const JsonPointer updateInterval("updateInterval");
  static const JsonPointer name("name");
  static const JsonPointer state("state");
  static const JsonPointer variables("variables");
  static const JsonPointer value("value");

  SavedScripts res;
  if (element.at_pointer(updateDue.GetData()).error() ==
      simdjson::error_code::SUCCESS) {
    ReadEx(element, updateDue, &res.updateDue);
  }
  if (element.at_pointer(updateInterval.GetData()).error() ==
      simdjson::error_code::SUCCESS) {
    ReadEx(element, updateInterval, &res.updateInterval);
  }
  std::vector<simdjson::dom::element> jScripts;
  ReadVector(element, list, &jScripts);
  for (auto& jScript : jScripts) {
    SavedScript script;
    ReadEx(jScript, name, &script.name);
    ReadEx(jScript, state, &script.state);
    std::vector<simdjson::dom::element> jVariables;
    ReadVector(jScript, variables, &jVariables);
    for (auto& jVariable : jVariables) {
      std::string variableName, variableValue;
      ReadEx(jVariable, name, &variableName);
      ReadEx(jVariable, value, &variableValue);
      script.variables.emplace_back(std::move(variableName),
                                    std::move(variableValue));
    }
    res.scripts.push_back(std::move(script));
  }
  return res;
}

void LearnedSpells::LearnSpell(const Data::key_type spellId)
{
  _learnedSpellIds.emplace(spellId);
}

void LearnedSpells::ForgetSpell(const Data::key_type spellId)
{
  _learnedSpellIds.erase(spellId);
}

size_t LearnedSpells::Count() const noexcept
{
  return _learnedSpellIds.size();
}

bool LearnedSpells::IsSpellLearned(const Data::key_type spellId) const
{
  return _learnedSpellIds.count(spellId) != 0;
}

std::vector<LearnedSpells::Data::key_type> LearnedSpells::GetLearnedSpells()
  const
{
  return std::vector(_learnedSpellIds.begin(), _learnedSpellIds.end());
}
