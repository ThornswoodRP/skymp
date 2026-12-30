#include "ScampServer.h"

#include "Bot.h"
#include "ActionListener.h"
#include "EvaluateTemplate.h"
#include "ConditionsEvaluator.h"
#include "FormCallbacks.h"
#include "FormDesc.h"
#include "FerryDeckPose.h"
#include "GamemodeApi.h"
#include "MpChangeForms.h"
#include "NapiHelper.h"
#include "NetworkingCombined.h"
#include "PacketHistoryWrapper.h"
#include "PapyrusUtils.h"
#include "Quests.h"
#include "ScampServerListener.h"
#include "ServerNpcSpells.h"
#include "SpellHolds.h"
#include "condition_functions/ConditionFunctionFactory.h"
#include "formulas/DamageMultConditionalFormula.h"
#include "formulas/DamageMultFormula.h"
#include "formulas/SweetPieDamageFormula.h"
#include "formulas/SweetPieSpellDamageFormula.h"
#include "formulas/TES5DamageFormula.h"
#include "gamemode_events/DeathEvent.h"
#include "libespm/CompressedFieldsCache.h"
#include "libespm/IterateFields.h"
#include "libespm/GroupUtils.h"
#include "libespm/ObjectBounds.h"
#include "libespm/REFR.h"
#include "libespm/Utils.h"
#include "papyrus-vm/Utils.h"
#include "property_bindings/PropertyBindingFactory.h"
#include "script_storages/ScriptStorageFactory.h"
#include <algorithm>
#include <antigo/Context.h>
#include <antigo/ExecutionData.h>
#include <antigo/ResolvedContext.h>
#include <cassert>
#include <cctype>
#include <cmath>
#include <database_drivers/DatabaseFactory.h>
#include <database_drivers/PrivateEconomyLedger.h>
#include <database_drivers/utils/StableIds.h>
// After PrivateEconomyLedger.h, which brings in Windows.h on Windows already.
#include "WholeFileWrite.h"
#include <limits>
#include <memory>
#include <napi.h>
#include <prometheus/core.h>
#include <save_storages/SaveStorageFactory.h>
#include <spdlog/sinks/stdout_color_sinks.h>
#include <sstream>
#include <stdexcept>
#include <string_view>
#include <unordered_map>

enum class CallType
{
  Method,
  Global
};

namespace {

constexpr size_t kMockServerIdx = 1;

std::shared_ptr<spdlog::logger>& GetLogger()
{
  static auto g_logger = spdlog::stdout_color_mt("console");
  return g_logger;
}

std::string GetPropertyAlphabet()
{
  std::string alphabet;
  for (char c = 'a'; c <= 'z'; c++) {
    alphabet += c;
  }
  for (char c = 'A'; c <= 'Z'; c++) {
    alphabet += c;
  }
  for (char c = '0'; c <= '9'; c++) {
    alphabet += c;
  }
  alphabet += '_';
  return alphabet;
}

}

Napi::FunctionReference ScampServer::constructor;

Napi::Object ScampServer::Init(Napi::Env env, Napi::Object exports)
{
  Napi::Function func = DefineClass(
    env, "ScampServer",
    { InstanceMethod("_setSelf", &ScampServer::_SetSelf),
      InstanceMethod("attachSaveStorage", &ScampServer::AttachSaveStorage),
      InstanceMethod("completeSavesForShutdown", &ScampServer::CompleteSavesForShutdown),
      InstanceMethod("validateInventoryTransaction", &ScampServer::ValidateInventoryTransaction),
      InstanceMethod("validateInventoryAdmission", &ScampServer::ValidateInventoryAdmission),
      InstanceMethod("writePrivateEconomyLedger", &ScampServer::WritePrivateEconomyLedger),
      InstanceMethod("writeFileWhole", &ScampServer::WriteFileWhole),
      InstanceMethod("tick", &ScampServer::Tick),
      InstanceMethod("getRealmClock", &ScampServer::GetRealmClock),
      InstanceMethod("setRealmClock", &ScampServer::SetRealmClock),
      InstanceMethod("on", &ScampServer::On),
      InstanceMethod("createActor", &ScampServer::CreateActor),
      InstanceMethod("setUserActor", &ScampServer::SetUserActor),
      InstanceMethod("getUserActor", &ScampServer::GetUserActor),
      InstanceMethod("getUserGuid", &ScampServer::GetUserGuid),
      InstanceMethod("isConnected", &ScampServer::IsConnected),
      InstanceMethod("getActorPos", &ScampServer::GetActorPos),
      InstanceMethod("getActorCellOrWorld", &ScampServer::GetActorCellOrWorld),
      InstanceMethod("getActorName", &ScampServer::GetActorName),
      InstanceMethod("destroyActor", &ScampServer::DestroyActor),
      InstanceMethod("setRaceMenuOpen", &ScampServer::SetRaceMenuOpen),
      InstanceMethod("getActorsByProfileId",
                     &ScampServer::GetActorsByProfileId),
      InstanceMethod("getUnreadableChangeForms",
                     &ScampServer::GetUnreadableChangeForms),
      InstanceMethod("setEnabled", &ScampServer::SetEnabled),
      InstanceMethod("createBot", &ScampServer::CreateBot),
      InstanceMethod("getUserByActor", &ScampServer::GetUserByActor),
      InstanceMethod("getUserIp", &ScampServer::GetUserIp),
      InstanceMethod("getConnectionStats", &ScampServer::GetConnectionStats),
      InstanceMethod("kick", &ScampServer::Kick),

      InstanceMethod("getLocalizedString", &ScampServer::GetLocalizedString),
      InstanceMethod("getServerSettings", &ScampServer::GetServerSettings),
      InstanceMethod("clear", &ScampServer::Clear),
      InstanceMethod("makeProperty", &ScampServer::MakeProperty),
      InstanceMethod("makeEventSource", &ScampServer::MakeEventSource),
      InstanceMethod("get", &ScampServer::Get),
      InstanceMethod("set", &ScampServer::Set),
      InstanceMethod("compareAndSetInventory",
                     &ScampServer::CompareAndSetInventory),
      InstanceMethod("setInventoriesTogether",
                     &ScampServer::SetInventoriesTogether),
      InstanceMethod("compareAndSetInventoryAndProperty",
                     &ScampServer::CompareAndSetInventoryAndProperty),
      InstanceMethod("compareAndSetActorProperty",
                     &ScampServer::CompareAndSetActorProperty),
      InstanceMethod("getInventoryReceipt", &ScampServer::GetInventoryReceipt),
      InstanceMethod("getSavedInventoryReceipt",
                     &ScampServer::GetSavedInventoryReceipt),
      InstanceMethod("place", &ScampServer::Place),
      InstanceMethod("placeFerryDeck", &ScampServer::PlaceFerryDeck),
      InstanceMethod("canPlaceFerryDeck", &ScampServer::CanPlaceFerryDeck),
      InstanceMethod("moveFerryDeck", &ScampServer::MoveFerryDeck),
      InstanceMethod("carryFerryPassengers", &ScampServer::CarryFerryPassengers),
      InstanceMethod("retireFerryDeck", &ScampServer::RetireFerryDeck),
      InstanceMethod("cleanupFerryDecks", &ScampServer::CleanupFerryDecks),
      InstanceMethod("projectFerryPassenger", &ScampServer::ProjectFerryPassenger),
      InstanceMethod("placeDisabledFurniture",
                     &ScampServer::PlaceDisabledFurniture),
      InstanceMethod("lookupEspmRecordById",
                     &ScampServer::LookupEspmRecordById),
      InstanceMethod("compareAndSetActorPropertyAndSpells", &ScampServer::CompareAndSetActorPropertyAndSpells),
      InstanceMethod("compareAndSetActorInventoryAndEquipment", &ScampServer::CompareAndSetActorInventoryAndEquipment),
      InstanceMethod("getActorLearnedSpells", &ScampServer::GetActorLearnedSpells),
      InstanceMethod("getEspmLoadOrder", &ScampServer::GetEspmLoadOrder),
      InstanceMethod("getNeighborsByPosition",
                     &ScampServer::GetNeighborsByPosition),
      InstanceMethod("getAllForms", &ScampServer::GetAllForms),
      InstanceMethod("loadNpcBatch", &ScampServer::LoadNpcBatch),
      InstanceMethod("prepareNpcLoad", &ScampServer::PrepareNpcLoad),
      InstanceMethod("setNpcServerControlled", &ScampServer::SetNpcServerControlled),
      InstanceMethod("setNpcDifficultyTier", &ScampServer::SetNpcDifficultyTier),
      InstanceMethod("getCombatRuleOverrides", &ScampServer::GetCombatRuleOverrides),
      InstanceMethod("setCombatRuleOverrides", &ScampServer::SetCombatRuleOverrides),
      InstanceMethod("supportsPlayerBaseMovement", &ScampServer::SupportsPlayerBaseMovement),
      InstanceMethod("getPlayerBaseCatalog", &ScampServer::GetPlayerBaseCatalog),
      InstanceMethod("setPlayerBaseOverrides", &ScampServer::SetPlayerBaseOverrides),
      InstanceMethod("getPlayerBaseValues", &ScampServer::GetPlayerBaseValues),
      InstanceMethod("getSpellDamageCatalog", &ScampServer::GetSpellDamageCatalog),
      InstanceMethod("setSpellDamageOverrides", &ScampServer::SetSpellDamageOverrides),
      InstanceMethod("getEquipmentBaseCatalog", &ScampServer::GetEquipmentBaseCatalog),
      InstanceMethod("setEquipmentBaseOverrides", &ScampServer::SetEquipmentBaseOverrides),
      InstanceMethod("getCraftingEditorCatalog", &ScampServer::GetCraftingEditorCatalog),
      InstanceMethod("setCraftingEditorOverrides", &ScampServer::SetCraftingEditorOverrides),
      InstanceMethod("configureDungeonReward", &ScampServer::ConfigureDungeonReward),
      InstanceMethod("setNpcCombatStats", &ScampServer::SetNpcCombatStats),
      InstanceMethod("setRisen", &ScampServer::SetRisen),
      InstanceMethod("getPersistenceCapabilities", &ScampServer::GetPersistenceCapabilities),
      InstanceMethod("beginPersistenceFence", &ScampServer::BeginPersistenceFence),
      InstanceMethod("pollPersistenceFence", &ScampServer::PollPersistenceFence),
      InstanceMethod("cancelPersistenceFence", &ScampServer::CancelPersistenceFence),
      InstanceMethod("updateNpcMovement", &ScampServer::UpdateNpcMovement),
      InstanceMethod("stopNpcMovement", &ScampServer::StopNpcMovement),
      InstanceMethod("getNavmeshRecords", &ScampServer::GetNavmeshRecords),
      InstanceMethod("getNavmeshObstacles", &ScampServer::GetNavmeshObstacles),
      InstanceMethod("getNpcAIState", &ScampServer::GetNpcAIState),
      InstanceMethod("getActorRuntimeIdentity", &ScampServer::GetActorRuntimeIdentity),
      InstanceMethod("beginObservation", &ScampServer::BeginObservation),
      InstanceMethod("supportsDetachedObservation", &ScampServer::SupportsDetachedObservation),
      InstanceMethod("isObservationActive", &ScampServer::IsObservationActive),
      InstanceMethod("renewObservation", &ScampServer::RenewObservation),
      InstanceMethod("endObservation", &ScampServer::EndObservation),
      InstanceMethod("supportsMountAuthority", &ScampServer::SupportsMountAuthority),
      InstanceMethod("supportsHeavyArmourSwimming", &ScampServer::SupportsHeavyArmourSwimming),
      InstanceMethod("getFactionReactions", &ScampServer::GetFactionReactions),
      InstanceMethod("serverNpcAttack", &ScampServer::ServerNpcAttack),
      InstanceMethod("serverNpcShoot", &ScampServer::ServerNpcShoot),
      InstanceMethod("serverNpcSwapWeapon", &ScampServer::ServerNpcSwapWeapon),
      InstanceMethod("serverNpcCast", &ScampServer::ServerNpcCast),
      InstanceMethod("getServerNpcSpells", &ScampServer::GetServerNpcSpells),
      InstanceMethod("freezeActor", &ScampServer::FreezeActor),
      InstanceMethod("isActorInvisible", &ScampServer::IsActorInvisible),
      InstanceMethod("endSpellHold", &ScampServer::EndSpellHold),
      InstanceMethod("getServerNpcMoves", &ScampServer::GetServerNpcMoves),
      InstanceMethod("setNpcBlocking", &ScampServer::SetNpcBlocking),
      InstanceMethod("staggerNpc", &ScampServer::StaggerNpc),
      InstanceMethod("damageActor", &ScampServer::DamageActor),
      InstanceMethod("standStill", &ScampServer::StandStill),
      InstanceMethod("setAttackTimings", &ScampServer::SetAttackTimings),
      InstanceMethod("sheatheNpcWeapon", &ScampServer::SheatheNpcWeapon),
      InstanceMethod("playNpcIdle", &ScampServer::PlayNpcIdle),
      InstanceMethod("getLoadedFormCount", &ScampServer::GetLoadedFormCount),
      InstanceMethod("setNpcPlacementExclusions", &ScampServer::SetNpcPlacementExclusions),
      InstanceMethod("setServerMadeNpcPlacements", &ScampServer::SetServerMadeNpcPlacements),
      InstanceMethod("setNamesKnownOnly", &ScampServer::SetNamesKnownOnly),
      InstanceMethod("putRoomsBack", &ScampServer::PutRoomsBack),
      InstanceMethod("setKnownNames", &ScampServer::SetKnownNames),
      InstanceMethod("setMemberRobes", &ScampServer::SetMemberRobes),
      InstanceMethod("setOwnRobes", &ScampServer::SetOwnRobes),
      InstanceMethod("getLoadedNpcIds", &ScampServer::GetLoadedNpcIds),
      InstanceMethod("hasForm", &ScampServer::HasForm),
      InstanceMethod("getDescFromId", &ScampServer::GetDescFromId),
      InstanceMethod("getIdFromDesc", &ScampServer::GetIdFromDesc),
      InstanceMethod("encodeInventory", &ScampServer::EncodeInventory),
      InstanceMethod("decodeInventory", &ScampServer::DecodeInventory),
      InstanceMethod("callPapyrusFunction", &ScampServer::CallPapyrusFunction),
      InstanceMethod("registerPapyrusFunction",
                     &ScampServer::RegisterPapyrusFunction),
      InstanceMethod("sendCustomPacket", &ScampServer::SendCustomPacket),
      InstanceMethod("setPacketHistoryRecording",
                     &ScampServer::SetPacketHistoryRecording),
      InstanceMethod("getPacketHistory", &ScampServer::GetPacketHistory),
      InstanceMethod("clearPacketHistory", &ScampServer::ClearPacketHistory),
      InstanceMethod("requestPacketHistoryPlayback",
                     &ScampServer::RequestPacketHistoryPlayback),
      InstanceMethod("findFormsByPropertyValue",
                     &ScampServer::FindFormsByPropertyValue),
      InstanceMethod("getPrometheusMetrics",
                     &ScampServer::GetPrometheusMetrics),
      InstanceMethod("_sp3ListClasses", &ScampServer::SP3ListClasses),
      InstanceMethod("_sp3GetBaseClass", &ScampServer::SP3GetBaseClass),
      InstanceMethod("_sp3ListStaticFunctions",
                     &ScampServer::SP3ListStaticFunctions),
      InstanceMethod("_sp3ListMethods", &ScampServer::SP3ListMethods),
      InstanceMethod("_sp3GetFunctionImplementation",
                     &ScampServer::SP3GetFunctionImplementation),
      InstanceMethod("_sp3DynamicCast", &ScampServer::SP3DynamicCast) });
  constructor = Napi::Persistent(func);
  constructor.SuppressDestruct();
  exports.Set("ScampServer", func);

  exports.Set("writeLogs", Napi::Function::New(env, WriteLogs));
  exports.Set("writeFileWhole",
              Napi::Function::New(env, WriteFileWholeExport));
  return exports;
}

Napi::Value ScampServer::WriteLogs(const Napi::CallbackInfo& info)
{
  try {
    Napi::String logLevel = info[0].As<Napi::String>();
    Napi::String message = info[1].As<Napi::String>();

    auto messageStr = static_cast<std::string>(message);
    while (!messageStr.empty() && messageStr.back() == '\n') {
      messageStr.pop_back();
    }

    if (static_cast<std::string>(logLevel) == "info") {
      GetLogger()->info(messageStr);
    } else if (static_cast<std::string>(logLevel) == "error") {
      GetLogger()->error(messageStr);
    }
  } catch (std::exception& e) {
    // No sense to rethrow, NodeJS will unlikely be able to print this
    // exception
    GetLogger()->error("ScampServer::WriteLogs - {}", e.what());
  }
  return info.Env().Undefined();
}

ScampServer::ScampServer(const Napi::CallbackInfo& info)
  : ObjectWrap(info)
  , tickEnv(info.Env())
{
  try {
    promRegistry = std::make_shared<prometheus::Registry>();
    partOne = std::make_shared<PartOne>();
    listener = std::make_shared<ScampServerListener>(*this);
    partOne->AddListener(listener);

    std::string serverSettingsJson =
      static_cast<std::string>(info[0].As<Napi::String>());

    serverMock = std::make_shared<Networking::MockServer>();

    std::string dataDir;

    const auto& logger = GetLogger();
    partOne->AttachLogger(logger);

    auto serverSettings = nlohmann::json::parse(serverSettingsJson);

    // TODO: rework parsing with archives?
    std::string listenHost;
    if (auto it = serverSettings.find("listenHost");
        it != serverSettings.end()) {
      listenHost = it.value().get<std::string>();
    }
    uint32_t listenPort = serverSettings.at("port").get<uint32_t>();
    uint32_t maxPlayers = serverSettings.at("maxPlayers").get<uint32_t>();

    if (serverSettings.find("weaponStaminaModifiers") !=
        serverSettings.end()) {
      if (serverSettings.at("weaponStaminaModifiers").is_object()) {
        auto modifiers = serverSettings.at("weaponStaminaModifiers")
                           .get<std::unordered_map<std::string, float>>();
        if (modifiers.empty()) {
          logger->info("\"weaponStaminaModifiers field is empty. Using "
                       "default values for stamina managment instead.\"");
        } else {
          logger->info(
            "Using keywords based stamina forfeits for players attacks");
        }
        partOne->animationSystem.SetWeaponStaminaModifiers(
          std::move(modifiers));
      }
    } else {
      logger->info("\"weaponStaminaModifiers field is missing. Using "
                   "default values for stamina managment instead.\"");
    }

    if (serverSettings["logLevel"].is_string()) {
      const auto level = spdlog::level::from_str(serverSettings["logLevel"]);
      logger->set_level(level);
      spdlog::set_level(level);
      logger->info("set log level to {}",
                   spdlog::level::to_string_view(logger->level()));
    }

    if (serverSettings.find("npcEnabled") != serverSettings.end()) {
      bool enabled = serverSettings.at("npcEnabled").get<bool>();
      partOne->worldState.npcEnabled = enabled;
      if (enabled) {
        spdlog::info("NPCs are enabled");
      } else {
        spdlog::info("NPCs are disabled");
      }
    } else {
      spdlog::info(
        "npcEnabled option is not found in the server configuration file. "
        "Disabling NPCs by default");
    }

    // THORNSWOOD. The three NPC gates, reachable from the config at last.
    //
    // Which races the server will take over. Absent, the built-in list
    // applies. Present, it replaces it outright, so an empty array means the
    // server will take on anybody.
    if (serverSettings.find("bannedEspmCharacterRaceIds") !=
        serverSettings.end()) {
      auto& node = serverSettings.at("bannedEspmCharacterRaceIds");
      if (node.is_array()) {
        std::vector<uint32_t> banned;
        for (const auto& entry : node) {
          banned.push_back(entry.get<uint32_t>());
        }
        partOne->worldState.bannedEspmCharacterRaceIds = banned;
        spdlog::info("bannedEspmCharacterRaceIds overridden, {} races banned",
                     banned.size());
      } else {
        spdlog::error("bannedEspmCharacterRaceIds must be an array, ignoring");
      }
    }

    if (serverSettings.find("npcAllowEssential") != serverSettings.end()) {
      bool v = serverSettings.at("npcAllowEssential").get<bool>();
      partOne->worldState.npcAllowEssential = v;
      spdlog::info("essential, protected and unique NPCs are {}",
                   v ? "allowed" : "skipped");
    }

    if (serverSettings.find("equipItemAttemptEnabled") !=
        serverSettings.end()) {
      bool v = serverSettings.at("equipItemAttemptEnabled").get<bool>();
      partOne->worldState.equipItemAttemptEnabled = v;
      spdlog::info("the gamemode's per-item equip check is {}",
                   v ? "on" : "off");
    }

    if (serverSettings.find("equipmentSlotCheckEnabled") !=
        serverSettings.end()) {
      bool v = serverSettings.at("equipmentSlotCheckEnabled").get<bool>();
      partOne->worldState.equipmentSlotCheckEnabled = v;
      spdlog::info("armour slot conflict check is {}", v ? "on" : "off");
    }

    if (serverSettings.find("equipmentSpellCheckEnabled") !=
        serverSettings.end()) {
      bool v = serverSettings.at("equipmentSpellCheckEnabled").get<bool>();
      partOne->worldState.equipmentSpellCheckEnabled = v;
      spdlog::info("equipped spell must be server granted: {}",
                   v ? "yes" : "no");
    }

    if (serverSettings.find("equipmentInventoryCheckEnabled") !=
        serverSettings.end()) {
      bool v =
        serverSettings.at("equipmentInventoryCheckEnabled").get<bool>();
      partOne->worldState.equipmentInventoryCheckEnabled = v;
      spdlog::info("an unknown worn item refuses the whole update: {}",
                   v ? "yes" : "no, it is dropped and the rest is kept");
    }

    if (serverSettings.find("npcAllowCrimeFaction") != serverSettings.end()) {
      bool v = serverSettings.at("npcAllowCrimeFaction").get<bool>();
      partOne->worldState.npcAllowCrimeFaction = v;
      spdlog::info("crime faction NPCs, guards included, are {}",
                   v ? "allowed" : "skipped");
    }

    if (serverSettings.find("npcSettings") != serverSettings.end()) {
      if (serverSettings.at("npcSettings").is_object()) {
        std::unordered_map<std::string, WorldState::NpcSettingsEntry>
          npcSettings;
        // THORNSWOOD. This read "default", "spawnInInterior" and
        // "spawnInExterior" from the root of the settings document rather than
        // from inside npcSettings, which is plainly not what was meant and
        // which throws on startup the moment anyone adds a root level
        // "default" key without two more beside it. Looked up where they
        // belong now.
        auto& npcSettingsNode = serverSettings.at("npcSettings");
        if (npcSettingsNode.find("default") != npcSettingsNode.end()) {
          auto& def = npcSettingsNode.at("default");
          partOne->worldState.defaultSetting.spawnInInterior =
            def.value("spawnInInterior", true);
          partOne->worldState.defaultSetting.spawnInExterior =
            def.value("spawnInExterior", true);
          partOne->worldState.defaultSetting.overriden = true;
        }
        for (const auto& field : serverSettings["npcSettings"].items()) {
          WorldState::NpcSettingsEntry entry;
          if (field.value().find("spawnInInterior") != field.value().end()) {
            entry.spawnInInterior =
              field.value().at("spawnInInterior").get<bool>();
          }
          if (field.value().find("spawnInExterior") != field.value().end()) {
            entry.spawnInExterior =
              field.value().at("spawnInExterior").get<bool>();
          }
          npcSettings[field.key()] = entry;
        }
        partOne->worldState.SetNpcSettings(std::move(npcSettings));
        spdlog::info("NPCs' settings have been loaded susccessfully");
      }
    } else {
      std::stringstream msg;
      msg << "\"npcSettings\" weren't found in the server configuration "
             "file.";
      msg << (partOne->worldState.npcEnabled
                ? "Allowing all npc by default"
                : "NPCs are disabled due to \"npcEnabled\": ")
          << std::boolalpha << partOne->worldState.npcEnabled;
      spdlog::info(msg.str());
    }

    if (serverSettings.find("enableConsoleCommandsForAll") !=
        serverSettings.end()) {
      if (serverSettings.at("enableConsoleCommandsForAll").is_boolean()) {
        bool enableConsoleCommandsForAll =
          serverSettings["enableConsoleCommandsForAll"].get<bool>();
        spdlog::info("enableConsoleCommandsForAll is explicitly set to {}",
                     enableConsoleCommandsForAll);
        partOne->worldState.SetEnableConsoleCommandsForAllSetting(
          enableConsoleCommandsForAll);
      } else {
        spdlog::error("Unexpected value of enableConsoleCommandsForAll "
                      "setting, should be true or false");
      }
    }

    partOne->worldState.isPapyrusHotReloadEnabled =
      serverSettings.count("isPapyrusHotReloadEnabled") != 0 &&
      serverSettings.at("isPapyrusHotReloadEnabled").get<bool>();
    logger->info("Hot reload is {} for Papyrus",
                 partOne->worldState.isPapyrusHotReloadEnabled ? "enabled"
                                                               : "disabled");

    if (serverSettings["dataDir"] != nullptr) {
      dataDir = serverSettings["dataDir"];
    } else {
      throw std::runtime_error("missing 'dataDir' in server-settings.json");
    }
    logger->info("Using data dir '{}'", dataDir);

    std::vector<std::filesystem::path> pluginPaths = {
      std::filesystem::path(dataDir) / "Skyrim.esm",
      std::filesystem::path(dataDir) / "Update.esm",
      std::filesystem::path(dataDir) / "Dawnguard.esm",
      std::filesystem::path(dataDir) / "HearthFires.esm",
      std::filesystem::path(dataDir) / "Dragonborn.esm"
    };
    if (serverSettings["loadOrder"].is_array()) {
      pluginPaths.clear();
      for (size_t i = 0; i < serverSettings["loadOrder"].size(); ++i) {
        std::filesystem::path loadOrderElement =
          static_cast<std::string>(serverSettings["loadOrder"][i]);
        if (loadOrderElement.is_absolute()) {
          pluginPaths.push_back(loadOrderElement);
        } else {
          pluginPaths.push_back(dataDir / loadOrderElement);
        }
      }
    }

    if (serverSettings["lang"] != nullptr) {
      logger->info("Run localization provider");
      defaultLanguage = serverSettings["lang"];
      localizationProviders[defaultLanguage] =
        std::make_shared<LocalizationProvider>(serverSettings["dataDir"],
                                               defaultLanguage);
    }

    // Thornswood #1602. Every plugin is read into memory here, once, before
    // the server takes a connection. The default maps each file and reads a
    // record only when something first asks for it, and the first time
    // somebody walks into a cell that is thousands of page faults served from
    // the VPS disk on the main thread. Measured 4 Oct on dev: the loop stopped
    // for 25 to 29 s at each new cell, the main thread waiting on PageIn with
    // no CPU, about 380 pages a second coming in from disk and 10 GB of
    // memory free. Read up front, a cell's records are already in memory.
    uintmax_t pluginBytes = 0;
    float pluginSeconds = 0.f;
    auto espm = new espm::Loader(
      pluginPaths,
      [&pluginBytes, &pluginSeconds](std::string, float readDuration,
                                     float parseDuration, uintmax_t fileSize) {
        pluginBytes += fileSize;
        pluginSeconds += readDuration + parseDuration;
      },
      espm::Loader::BufferType::AllocatedBuffer);
    logger->info("Read {} plugins ({} MB) into memory in {:.1f} s",
                 pluginPaths.size(), pluginBytes / (1024 * 1024),
                 pluginSeconds);
    // Thornswood #1715. Which of them are light is read from each file's
    // TES4 header (ESL flag 0x200) or an .esl extension, the game's rule, so
    // nothing in the settings says it. This line is how to see what the
    // server made of the list.
    logger->info(
      "Load order: {} full plugins and {} light plugins",
      espm->GetLoadOrder().GetNumFullPlugins(),
      espm->GetLoadOrder().GetNumLightPlugins());
    std::string password = serverSettings.contains("password")
      ? std::string(kNetworkingPasswordPrefix) +
        static_cast<std::string>(serverSettings["password"])
      : std::string(kNetworkingPasswordPrefix);
    auto realServer =
      Networking::CreateServer(listenHost.c_str(), listenPort, maxPlayers,
                               password.data(), promRegistry);

    static_assert(kMockServerIdx == 1);
    server = Networking::CreateCombinedServer({ realServer, serverMock });

    partOne->SetSendTarget(server.get());

    // THORNSWOOD (Thornswood #9058): moves relayed per network pump, spread
    // over the cores once a batch is big enough to pay for it. On unless
    // server-settings.json's "moveRelays" says otherwise.
    partOne->GetMoveRelays().Configure(
      MoveRelayConfig::FromServerSettings(serverSettings));
    logger->info("Move relays: {}, {} worker threads, at least {} relays a "
                 "batch before a worker is woken",
                 partOne->GetMoveRelays().GetConfig().enabled ? "batched"
                                                              : "at once",
                 partOne->GetMoveRelays().GetWorkerCount(),
                 partOne->GetMoveRelays().GetConfig().minRelaysToOffload);

    const auto conditionFunctionMap =
      ConditionFunctionFactory::CreateConditionFunctions();
    partOne->worldState.conditionFunctionMap = conditionFunctionMap;

    auto sweetPieDamageFormulaSettings =
      serverSettings["sweetPieDamageFormulaSettings"];

    auto sweetPieSpellDamageFormulaSettings =
      serverSettings["sweetPieSpellDamageFormulaSettings"];

    auto damageMultFormulaSettings =
      serverSettings["damageMultFormulaSettings"];

    auto damageMultConditionalFormulaSettings =
      serverSettings["damageMultConditionalFormulaSettings"];

    auto conditionsEvaluatorSettings =
      serverSettings["conditionsEvaluatorSettings"];

    std::unique_ptr<IDamageFormula> formula;
    formula = std::make_unique<TES5DamageFormula>(
      TES5DamageFormula::RandomCriticalRoll());
    formula = std::make_unique<DamageMultFormula>(std::move(formula),
                                                  damageMultFormulaSettings);
    formula = std::make_unique<SweetPieDamageFormula>(
      std::move(formula), sweetPieDamageFormulaSettings);
    formula = std::make_unique<SweetPieSpellDamageFormula>(
      std::move(formula), sweetPieSpellDamageFormulaSettings);
    formula = std::make_unique<DamageMultConditionalFormula>(
      std::move(formula), damageMultConditionalFormulaSettings,
      conditionsEvaluatorSettings,
      std::make_shared<ConditionFunctionMap>(conditionFunctionMap));
    partOne->SetDamageFormula(std::move(formula));

    partOne->worldState.AttachScriptStorage(
      ScriptStorageFactory::Create(serverSettings));

    partOne->AttachEspm(espm);
    // THORNSWOOD (Thornswood #8935). The movement check reads the bottom of
    // the world; read here, before any connection, not on the server loop.
    partOne->worldState.ReadWorldGround();
    partOne->animationSystem.Init(&partOne->worldState);

    if (conditionsEvaluatorSettings.is_object()) {
      partOne->worldState.conditionsEvaluatorSettings =
        ConditionsEvaluatorSettings::FromJson(conditionsEvaluatorSettings);
    }

    this->serverSettings = serverSettings;
    this->logger = logger;

    auto reloot = serverSettings["reloot"];
    for (auto it = reloot.begin(); it != reloot.end(); ++it) {
      std::string recordType = it.key();
      auto timeMs = static_cast<uint64_t>(it.value());
      auto time = std::chrono::milliseconds(1) * timeMs;
      partOne->worldState.SetRelootTime(recordType, time);
      logger->info("'{}' will be relooted every {} ms", recordType, timeMs);
    }

    auto it = serverSettings.find("forbiddenReloot");
    if (it != serverSettings.end() && (*it).is_array()) {
      partOne->worldState.SetForbiddenRelootTypes(
        (*it).get<std::set<std::string>>());
    }

    if (auto it = serverSettings.find("forbiddenBaseContainer");
        it != serverSettings.end() && it->is_array()) {
      auto types = it->get<std::set<std::string>>();
      partOne->worldState.SetForbiddenBaseContainerTypes(types);
      for (auto& type : types) {
        logger->info("'{}' references start with none of their record's "
                     "contents",
                     type);
      }
    }

    if (auto it = serverSettings.find("serverKey");
        it != serverSettings.end()) {
      auto serverKey = it.value();
      partOne->SetPrivateKey(serverKey["alias"].get<std::string>(),
                             serverKey["private"].get<std::string>());
    }

    if (auto it = serverSettings.find("enableGamemodeDataUpdatesBroadcast");
        it != serverSettings.end()) {
      bool enableBroadcast = it.value().get<bool>();
      partOne->EnableGamemodeDataUpdatesBroadcast(enableBroadcast);
    }

    auto res =
      NapiHelper::RunScript(Env(),
                            "let require = global.require || "
                            "global.process.mainModule.constructor._load; let "
                            "Emitter = require('events'); new Emitter");

    emitter = Napi::Persistent(res.As<Napi::Object>());
    emit = Napi::Persistent(emitter.Value().Get("emit").As<Napi::Function>());
  } catch (std::exception& e) {
    throw Napi::Error::New(info.Env(), (std::string)e.what());
  }
}

Napi::Value ScampServer::_SetSelf(const Napi::CallbackInfo& info)
{
  try {
    auto self = info[0].As<Napi::Object>();
    auto persistent = Napi::Persistent(self);
    this->self = std::move(persistent);
  } catch (std::exception& e) {
    throw Napi::Error::New(info.Env(), (std::string)e.what());
  }
  return info.Env().Undefined();
}

Napi::Value ScampServer::AttachSaveStorage(const Napi::CallbackInfo& info)
{
  try {
    auto db = DatabaseFactory::Create(serverSettings, logger, GetStableIds());
    auto saveStorage =
      Viet::SaveStorageFactory::Create<MpChangeForm, FormDesc>(db, logger);
    partOne->AttachSaveStorage(saveStorage);
    // THORNSWOOD (Thornswood #8191, #8377). The world is loaded now, with
    // the quests' saved states: the quests that were running resume and the
    // quests that start with the game and have no saved state start, with
    // their scripts and aliases'.
    if (partOne->worldState.HasEspm()) {
      partOne->worldState.GetQuests().StartQuests();
    }
  } catch (std::exception& e) {
    throw Napi::Error::New(info.Env(), (std::string)e.what());
  }
  return info.Env().Undefined();
}

Napi::Value ScampServer::WritePrivateEconomyLedger(const Napi::CallbackInfo& info)
{
  try {
    const auto name = NapiHelper::ExtractString(info[0], "ledger name");
    const auto bytes = NapiHelper::ExtractString(info[1], "ledger bytes");
    const auto privateDir = std::filesystem::u8path(serverSettings.value("privDir", "private"));
    // ui.ts createApp serves the literal data folder; dataDir locates game
    // resources and is not the HTTP root. Bind privacy to what is served.
    const auto servedDir = std::filesystem::u8path("data");
    ::WritePrivateEconomyLedger(privateDir, servedDir, name, bytes);
    return Napi::Boolean::New(info.Env(), true);
  } catch (std::exception& e) {
    throw Napi::Error::New(info.Env(), e.what());
  }
}

// mp.writeFileWhole(path, text) (Thornswood #2740): text, as UTF-8, replaces
// the file at path whole, for files other programs read while the server
// runs. WholeFileWrite.h says how and why. Throws, and leaves the file as it
// was, when it cannot.
Napi::Value ScampServer::WriteFileWhole(const Napi::CallbackInfo& info)
{
  return WriteFileWholeExport(info);
}

// The same write as the addon's export, writeFileWhole(path, text), which
// needs no ScampServer: the server writes data/manifest.json at start before
// it makes one (Thornswood #4624).
Napi::Value ScampServer::WriteFileWholeExport(const Napi::CallbackInfo& info)
{
  try {
    const auto path = NapiHelper::ExtractString(info[0], "path");
    const auto text = NapiHelper::ExtractString(info[1], "text");
    WholeFileWrite::Write(std::filesystem::u8path(path), text);
    return info.Env().Undefined();
  } catch (std::exception& e) {
    throw Napi::Error::New(info.Env(), e.what());
  }
}

namespace {
uint32_t InventoryActorId(const Napi::Value& value)
{
  const auto number = NapiHelper::ExtractDouble(value, "formId");
  if (!std::isfinite(number) || std::floor(number) != number || number <= 0 ||
      number > 0xffffffffu) {
    throw std::runtime_error("formId must be a positive uint32 integer");
  }
  return static_cast<uint32_t>(number);
}

Inventory InventorySnapshot(const Napi::Value& value)
{
  const auto dump = NapiHelper::Stringify(value.Env(), value);
  if (dump.size() > 128 * 1024) {
    throw std::runtime_error("Inventory snapshot exceeds 128 KiB");
  }
  const auto json = nlohmann::json::parse(dump);
  // FromJson refuses a number its field cannot hold (Thornswood #5819).
  auto inventory = Inventory::FromJson(json);
  if (inventory.ToJson() != json || !inventory.References().empty()) {
    throw std::runtime_error(
      "Inventory snapshot cannot be represented exactly");
  }
  return inventory;
}
}

Napi::Value ScampServer::ValidateInventoryTransaction(const Napi::CallbackInfo& info)
{
  try {
    MpObjectReference::ValidateTransactionInventory(InventorySnapshot(info[0]));
    return Napi::Boolean::New(info.Env(), true);
  } catch (std::exception& e) {
    throw Napi::Error::New(info.Env(), e.what());
  }
}

Napi::Value ScampServer::ValidateInventoryAdmission(const Napi::CallbackInfo& info)
{
  try {
    const auto id = InventoryActorId(info[0]);
    const auto runtime = partOne->worldState.GetFormAt<MpActor>(id).GetRuntimeIdentity();
    const auto inventory = InventorySnapshot(info[1]);
    MpObjectReference::ValidateTransactionInventory(inventory);
    auto& actor = partOne->worldState.GetFormAt<MpActor>(id);
    if (!actor.HasRuntimeIdentity(runtime)) return Napi::Boolean::New(info.Env(), false);
    actor.CheckInventoryAdmission(inventory);
    return Napi::Boolean::New(info.Env(), true);
  } catch (const std::exception& error) {
    throw Napi::Error::New(info.Env(), error.what());
  }
}

Napi::Value ScampServer::CompareAndSetInventory(const Napi::CallbackInfo& info)
{
  return CompareAndSetInventoryImpl(info, false);
}

Napi::Value ScampServer::CompareAndSetInventoryAndProperty(
  const Napi::CallbackInfo& info)
{
  return CompareAndSetInventoryImpl(info, true);
}

// mp.setInventoriesTogether(firstId, firstInventory, secondId,
// secondInventory) (Thornswood #5814): two people's packs, a trade's or a
// sale's, set together or neither (MpObjectReference::SetInventoriesTogether).
// Each inventory is what mp.set(id, 'inventory', ...) takes
// (Inventory::FromGamemodeJson): an entry names an item and holds from 1 to
// 4294967295 of it, and no number may be past its native field.
// True when both are set and saved. False when neither is, because either
// form cannot be saved now or was replaced while the inventories were read
// (reading them can run the gamemode's own code). Throws, with neither set,
// for anything it refuses.
Napi::Value ScampServer::SetInventoriesTogether(const Napi::CallbackInfo& info)
{
  try {
    const uint32_t ids[2] = { InventoryActorId(info[0]),
                              InventoryActorId(info[2]) };
    if (ids[0] == ids[1]) {
      throw std::runtime_error("setInventoriesTogether needs two forms");
    }
    auto& world = partOne->worldState;
    // Held, so neither form can be freed and its address given to another
    // while the inventories are read.
    std::shared_ptr<MpForm> held[2];
    std::optional<uint64_t> runtime[2];
    for (int i = 0; i < 2; ++i) {
      held[i] = world.LookupFormById(ids[i]);
      auto refr = held[i] ? held[i]->AsObjectReference() : nullptr;
      if (!refr) {
        throw std::runtime_error("setInventoriesTogether - form " +
                                 std::to_string(ids[i]) +
                                 " is not an object reference");
      }
      if (auto actor = refr->AsActor()) {
        runtime[i] = actor->GetRuntimeIdentity();
      }
    }
    Inventory inventories[2];
    for (int i = 0; i < 2; ++i) {
      const auto value = info[i * 2 + 1];
      const auto json =
        nlohmann::json::parse(NapiHelper::Stringify(info.Env(), value));
      inventories[i] = Inventory::FromGamemodeJson(json);
    }
    MpObjectReference* refs[2];
    for (int i = 0; i < 2; ++i) {
      if (world.LookupFormByIdNoLoad(ids[i]) != held[i]) {
        return Napi::Boolean::New(info.Env(), false);
      }
      refs[i] = held[i]->AsObjectReference();
      auto actor = refs[i]->AsActor();
      if (runtime[i] && (!actor || !actor->HasRuntimeIdentity(*runtime[i]))) {
        return Napi::Boolean::New(info.Env(), false);
      }
    }
    uint32_t saleKind = 0;
    if (info.Length() > 4 && !info[4].IsUndefined()) {
      const auto value = NapiHelper::ExtractDouble(info[4], "saleKind");
      if (!std::isfinite(value) || std::floor(value) != value || value < 0 ||
          value > 3) {
        throw std::runtime_error("Invalid sale kind");
      }
      saleKind = static_cast<uint32_t>(value);
    }
    return Napi::Boolean::New(
      info.Env(),
      MpObjectReference::SetInventoriesTogether(*refs[0], inventories[0],
                                                *refs[1], inventories[1], saleKind));
  } catch (const std::exception& error) {
    throw Napi::Error::New(info.Env(), error.what());
  }
}

Napi::Value ScampServer::CompareAndSetActorProperty(const Napi::CallbackInfo& info)
{
  try {
    const auto id = InventoryActorId(info[0]);
    const auto entryRuntime = partOne->worldState.GetFormAt<MpActor>(id).GetRuntimeIdentity();
    const auto profile = NapiHelper::ExtractDouble(info[1], "expectedProfileId");
    if (!std::isfinite(profile) || std::floor(profile) != profile ||
        profile <= 0 || profile > 2147483647)
      throw std::runtime_error("Actor profile must be a positive int32 integer");
    const auto input = NapiHelper::ExtractObject(info[2], "property");
    const auto runtime = NapiHelper::ExtractString(
      input.Get("expectedRuntimeIdentity"), "expectedRuntimeIdentity", std::nullopt, {1,20});
    if (runtime.front() == '0' || !std::all_of(runtime.begin(), runtime.end(),
        [](char c) {return c >= '0' && c <= '9';}))
      throw std::runtime_error("Invalid actor runtime identity");
    const auto runtimeValue = std::stoull(runtime);
    const auto name = NapiHelper::ExtractString(input.Get("name"), "property.name",
      GetPropertyAlphabet(), {1,128});
    const auto life = NapiHelper::ExtractDouble(input.Get("expectedLifeGeneration"), "lifeGeneration");
    if (!std::isfinite(life) || std::floor(life) != life || life < 0 || life > 9007199254740991.0)
      throw std::runtime_error("Actor lifeGeneration must be a nonnegative safe integer");
    const MpObjectReference::InventoryPropertyChange property{
      name, NapiHelper::Stringify(info.Env(), input.Get("expected")),
      NapiHelper::Stringify(info.Env(), input.Get("replacement")),
      static_cast<uint64_t>(life), runtimeValue};
    // JS getters/serialization may reload the gamemode or replace the actor.
    static const auto standard = PropertyBindingFactory().CreateStandardPropertyBindings();
    const auto found = gamemodeApiState.createdProperties.find(name);
    if (name.front() == '_' || standard.count(name) ||
        found == gamemodeApiState.createdProperties.end() ||
        found->second.isVisibleByOwner || found->second.isVisibleByNeighbors)
      throw std::runtime_error("Actor metadata requires a registered hidden custom property");
    auto& actor = partOne->worldState.GetFormAt<MpActor>(id);
    if (!actor.HasRuntimeIdentity(entryRuntime))return Napi::Boolean::New(info.Env(), false);
    return Napi::Boolean::New(info.Env(), actor.CompareAndSetActorProperty(
      static_cast<int32_t>(profile), property));
  } catch (const std::exception& error) {
    throw Napi::Error::New(info.Env(), error.what());
  }
}

Napi::Value ScampServer::GetActorLearnedSpells(const Napi::CallbackInfo& info)
{
  try {
    const auto id = InventoryActorId(info[0]);
    const auto spells = partOne->worldState.GetFormAt<MpActor>(id).GetSpellList();
    auto result = Napi::Array::New(info.Env(), spells.size());
    for (size_t i = 0; i < spells.size(); ++i)
      result.Set(static_cast<uint32_t>(i), Napi::Number::New(info.Env(), spells[i]));
    return result;
  } catch (const std::exception& error) {
    throw Napi::Error::New(info.Env(), error.what());
  }
}

Napi::Value ScampServer::CompareAndSetActorPropertyAndSpells(const Napi::CallbackInfo& info)
{
  try {
    const auto id = InventoryActorId(info[0]);
    const auto entryRuntime = partOne->worldState.GetFormAt<MpActor>(id).GetRuntimeIdentity();
    const auto profile = NapiHelper::ExtractDouble(info[1], "expectedProfileId");
    if (!std::isfinite(profile) || std::floor(profile) != profile || profile <= 0 || profile > 2147483647)
      throw std::runtime_error("Actor profile must be a positive int32 integer");
    const auto input = NapiHelper::ExtractObject(info[2], "property");
    const auto runtime = NapiHelper::ExtractString(input.Get("expectedRuntimeIdentity"), "expectedRuntimeIdentity", std::nullopt, {1,20});
    if (runtime.front() == '0' || !std::all_of(runtime.begin(), runtime.end(), [](char c) {return c >= '0' && c <= '9';}))
      throw std::runtime_error("Invalid actor runtime identity");
    const auto runtimeValue = std::stoull(runtime);
    const auto name = NapiHelper::ExtractString(input.Get("name"), "property.name", GetPropertyAlphabet(), {1,128});
    const auto life = NapiHelper::ExtractDouble(input.Get("expectedLifeGeneration"), "lifeGeneration");
    if (!std::isfinite(life) || std::floor(life) != life || life < 0 || life > 9007199254740991.0)
      throw std::runtime_error("Actor lifeGeneration must be a nonnegative safe integer");
    const MpObjectReference::InventoryPropertyChange property{
      name, NapiHelper::Stringify(info.Env(), input.Get("expected")),
      NapiHelper::Stringify(info.Env(), input.Get("replacement")), static_cast<uint64_t>(life), runtimeValue};
    const auto spells = [&](const char* key) {
      const auto value = input.Get(key);
      if (!value.IsArray()) throw std::runtime_error("Learned spells must be an array");
      const auto array = value.As<Napi::Array>();
      if (array.Length() > 4096) throw std::runtime_error("Too many learned spells");
      std::vector<uint32_t> ids;
      ids.reserve(array.Length());
      for (uint32_t i = 0; i < array.Length(); ++i) {
        const auto number = NapiHelper::ExtractDouble(array.Get(i), key);
        if (!std::isfinite(number) || std::floor(number) != number || number <= 0 || number >= 0xff000000)
          throw std::runtime_error("Invalid base spell id");
        ids.push_back(static_cast<uint32_t>(number));
      }
      return ids;
    };
    const auto expectedSpells = spells("expectedSpells");
    const auto replacementSpells = spells("replacementSpells");
    static const auto standard = PropertyBindingFactory().CreateStandardPropertyBindings();
    const auto found = gamemodeApiState.createdProperties.find(name);
    if (name.front() == '_' || standard.count(name) ||
        found == gamemodeApiState.createdProperties.end() ||
        found->second.isVisibleByNeighbors || found->second.isSession)
      throw std::runtime_error("Knowledge requires a registered saved custom "
                               "property hidden from neighbors");
    const bool visibleByOwner = found->second.isVisibleByOwner;
    auto& actor = partOne->worldState.GetFormAt<MpActor>(id);
    if (!actor.HasRuntimeIdentity(entryRuntime)) return Napi::Boolean::New(info.Env(), false);
    return Napi::Boolean::New(info.Env(), actor.CompareAndSetActorPropertyAndSpells(
      static_cast<int32_t>(profile), property, expectedSpells, replacementSpells, visibleByOwner));
  } catch (const std::exception& error) {
    throw Napi::Error::New(info.Env(), error.what());
  }
}

Napi::Value ScampServer::CompareAndSetActorInventoryAndEquipment(const Napi::CallbackInfo& info)
{
  try {
    const auto id = InventoryActorId(info[0]);
    const auto entryRuntime = partOne->worldState.GetFormAt<MpActor>(id).GetRuntimeIdentity();
    const auto profile = NapiHelper::ExtractDouble(info[1], "expectedProfileId");
    if (!std::isfinite(profile) || std::floor(profile) != profile ||
        profile <= 0 || profile > 2147483647) {
      throw std::runtime_error("Actor profile must be a positive int32 integer");
    }
    const auto input = NapiHelper::ExtractObject(info[2], "change");
    const auto runtime = NapiHelper::ExtractString(input.Get("expectedRuntimeIdentity"),
      "expectedRuntimeIdentity", std::nullopt, {1, 20});
    if (runtime.front() == '0' || !std::all_of(runtime.begin(), runtime.end(),
        [](char c) {return c >= '0' && c <= '9';})) {
      throw std::runtime_error("Invalid actor runtime identity");
    }
    const auto runtimeValue = std::stoull(runtime);
    const auto life = NapiHelper::ExtractDouble(input.Get("expectedLifeGeneration"), "lifeGeneration");
    if (!std::isfinite(life) || std::floor(life) != life || life < 0 || life > 9007199254740991.0) {
      throw std::runtime_error("Actor lifeGeneration must be a nonnegative safe integer");
    }
    const auto equipmentSnapshot = [&](const Napi::Value& value) {
      const auto dump = NapiHelper::Stringify(info.Env(), value);
      if (dump.size() > 128 * 1024) {
        throw std::runtime_error("Equipment snapshot exceeds 128 KiB");
      }
      const auto json = nlohmann::json::parse(dump);
      if (!json.is_object() || !json.contains("inv") ||
          !json["inv"].is_object() || !json["inv"].contains("entries") ||
          !json["inv"]["entries"].is_array()) {
        throw std::runtime_error("Invalid equipment snapshot");
      }
      const auto equipment = Equipment::FromJson(json);
      if (equipment.ToJson() != json) {
        throw std::runtime_error("Equipment snapshot cannot be represented exactly");
      }
      return equipment;
    };
    const MpActor::InventoryEquipmentChange change{
      InventorySnapshot(input.Get("expectedInventory")),
      InventorySnapshot(input.Get("replacementInventory")),
      equipmentSnapshot(input.Get("expectedEquipment")),
      equipmentSnapshot(input.Get("replacementEquipment")),
      static_cast<uint64_t>(life), runtimeValue};
    // Every getter/toJSON above may replace an actor, including one with the
    // same persisted form and profile. Fence the actual object seen at entry.
    auto& actor = partOne->worldState.GetFormAt<MpActor>(id);
    if (!actor.HasRuntimeIdentity(entryRuntime)) {
      return Napi::Boolean::New(info.Env(), false);
    }
    return Napi::Boolean::New(info.Env(), actor.CompareAndSetActorInventoryAndEquipment(
      static_cast<int32_t>(profile), change));
  } catch (const std::exception& error) {
    throw Napi::Error::New(info.Env(), error.what());
  }
}

Napi::Value ScampServer::CompareAndSetInventoryImpl(
  const Napi::CallbackInfo& info, bool withProperty)
{
  try {
    const auto id = InventoryActorId(info[0]);
    const auto entryRuntimeIdentity =
      partOne->worldState.GetFormAt<MpActor>(id).GetRuntimeIdentity();
    // Snapshot the optional fence before any other getter or serialization
    // can change its value or remove it to enter the legacy optional path.
    std::optional<Napi::Object> propertyInput;
    std::optional<uint64_t> expectedRuntimeIdentity;
    if (withProperty) {
      propertyInput = NapiHelper::ExtractObject(info[6], "property");
      if (propertyInput->Has("expectedRuntimeIdentity")) {
        const auto runtime = NapiHelper::ExtractString(
          propertyInput->Get("expectedRuntimeIdentity"), "expectedRuntimeIdentity",
          std::nullopt, {1, 20});
        if (runtime[0] == '0' || !std::all_of(runtime.begin(), runtime.end(),
            [](char c) { return c >= '0' && c <= '9'; })) {
          throw std::runtime_error("Invalid inventory runtime identity");
        }
        expectedRuntimeIdentity = std::stoull(runtime);
      }
    }
    const auto sequence = NapiHelper::ExtractDouble(info[4], "sequence");
    if (!std::isfinite(sequence) || std::floor(sequence) != sequence ||
        sequence <= 0 || sequence > 9007199254740991.0) {
      throw std::runtime_error(
        "Inventory sequence must be a positive safe integer");
    }
    const auto expected = InventorySnapshot(info[1]);
    const auto receipt = NapiHelper::ExtractString(info[2], "expectedReceipt",
                                                   std::nullopt, { 1, 1024 });
    const auto replacement = InventorySnapshot(info[3]);
    const auto profile =
      NapiHelper::ExtractDouble(info[5], "expectedProfileId");
    if (!std::isfinite(profile) || std::floor(profile) != profile ||
        profile <= 0 || profile > 2147483647) {
      throw std::runtime_error(
        "Inventory profile must be a positive int32 integer");
    }
    std::optional<MpObjectReference::InventoryPropertyChange> property;
    if (withProperty) {
      const auto& change = *propertyInput;
      const auto name = NapiHelper::ExtractString(
        change.Get("name"), "property.name", GetPropertyAlphabet(), { 1, 128 });
      const auto life = NapiHelper::ExtractDouble(
        change.Get("expectedLifeGeneration"), "lifeGeneration");
      if (!std::isfinite(life) || std::floor(life) != life ||
          life < 0 || life > 9007199254740991.0) {
        throw std::runtime_error("Inventory lifeGeneration must be a nonnegative safe integer");
      }
      property = MpObjectReference::InventoryPropertyChange{
        name, NapiHelper::Stringify(info.Env(), change.Get("expected")),
        NapiHelper::Stringify(info.Env(), change.Get("replacement")),
        static_cast<uint64_t>(life), expectedRuntimeIdentity
      };
      // Serialization can invoke JS getters/toJSON, including a gamemode
      // reload. Validate registration only after those callbacks finish.
      static const auto standard =
        PropertyBindingFactory().CreateStandardPropertyBindings();
      const auto found = gamemodeApiState.createdProperties.find(name);
      if (name == MpObjectReference::kInventoryReceiptProperty ||
          standard.count(name) || found == gamemodeApiState.createdProperties.end() ||
          found->second.isVisibleByOwner || found->second.isVisibleByNeighbors) {
        throw std::runtime_error(
          "Inventory transaction requires a registered hidden custom property");
      }
      const auto& browser = partOne->GetEspm().GetBrowser();
      for (const auto* snapshot : { &expected, &replacement }) {
        for (const auto& entry : snapshot->entries) {
          const auto base = browser.LookupById(entry.baseId).rec;
          // Thornswood #1649: a brewed bottle has no record; it is kept by
          // its contents under the id those contents give, and each effect
          // has to be a magic effect record.
          const bool madeOk = entry.made && !entry.made->effects.empty() &&
            entry.baseId == Inventory::MadeBaseId(*entry.made) &&
            std::all_of(entry.made->effects.begin(),
                        entry.made->effects.end(), [&](const auto& effect) {
                          const auto mgef =
                            browser.LookupById(effect.effectId).rec;
                          return mgef && mgef->GetType() == "MGEF";
                        });
          if (entry.made && !madeOk) {
            throw std::runtime_error("Invalid inventory transaction made item");
          }
          if (!madeOk && (!base || !espm::utils::IsItem(base->GetType()))) {
            throw std::runtime_error("Invalid inventory transaction base form");
          }
          // Thornswood #4513: an enchantment made on a piece has no record
          // either; it is kept by its contents under the id they give.
          const bool madeEnchantmentOk = entry.madeEnchantment &&
            !entry.madeEnchantment->effects.empty() &&
            entry.enchantmentId ==
              Inventory::MadeEnchantmentId(*entry.madeEnchantment) &&
            std::all_of(entry.madeEnchantment->effects.begin(),
                        entry.madeEnchantment->effects.end(),
                        [&](const auto& effect) {
                          const auto mgef =
                            browser.LookupById(effect.effectId).rec;
                          return mgef && mgef->GetType() == "MGEF";
                        });
          if (entry.madeEnchantment && !madeEnchantmentOk) {
            throw std::runtime_error(
              "Invalid inventory transaction made enchantment");
          }
          // Thornswood #10529: nor has a poison somebody mixed, which stays on
          // the blade it was put on by its contents.
          const bool madePoisonOk = entry.madePoison &&
            entry.madePoison->poison && !entry.madePoison->effects.empty() &&
            entry.poisonId == Inventory::MadeBaseId(*entry.madePoison) &&
            std::all_of(entry.madePoison->effects.begin(),
                        entry.madePoison->effects.end(),
                        [&](const auto& effect) {
                          const auto mgef =
                            browser.LookupById(effect.effectId).rec;
                          return mgef && mgef->GetType() == "MGEF";
                        });
          if (entry.madePoison && !madePoisonOk) {
            throw std::runtime_error(
              "Invalid inventory transaction made poison");
          }
          for (const auto& field : { std::make_pair(entry.enchantmentId, "ENCH"),
                                    std::make_pair(entry.poisonId, "ALCH") }) {
            const bool isMade = std::string(field.second) == "ENCH"
              ? madeEnchantmentOk
              : madePoisonOk;
            if (field.first && !isMade) {
              const auto record = browser.LookupById(*field.first).rec;
              if (!record || record->GetType() != field.second) {
                throw std::runtime_error("Invalid inventory transaction metadata form");
              }
            }
          }
        }
      }
    }
    auto& actor = partOne->worldState.GetFormAt<MpActor>(id);
    // Even reading fence presence/value can invoke a Proxy trap. Independently
    // fence the actual actor at API entry, including legacy optional callers.
    if (!actor.HasRuntimeIdentity(entryRuntimeIdentity)) {
      return Napi::Boolean::New(info.Env(), false);
    }
    if (actor.GetProfileId() != static_cast<int32_t>(profile)) {
      throw std::runtime_error(
        "Inventory profile does not match the expected human");
    }
    const auto changed = actor.CompareAndSetInventory(
      expected, receipt, replacement, static_cast<uint64_t>(sequence),
      property ? &*property : nullptr);
    return Napi::Boolean::New(info.Env(), changed);
  } catch (const std::exception& error) {
    throw Napi::Error::New(info.Env(), error.what());
  }
}

Napi::Value ScampServer::GetInventoryReceipt(const Napi::CallbackInfo& info)
{
  try {
    auto& actor =
      partOne->worldState.GetFormAt<MpActor>(InventoryActorId(info[0]));
    if (actor.GetProfileId() <= 0) {
      throw std::runtime_error("Inventory receipts require a human profile");
    }
    return Napi::String::New(info.Env(), actor.GetInventoryReceiptDump());
  } catch (const std::exception& error) {
    throw Napi::Error::New(info.Env(), error.what());
  }
}

Napi::Value ScampServer::GetSavedInventoryReceipt(
  const Napi::CallbackInfo& info)
{
  try {
    auto& world = partOne->worldState;
    auto& actor = world.GetFormAt<MpActor>(InventoryActorId(info[0]));
    return Napi::String::New(info.Env(),
                             world.GetSavedInventoryReceipt(actor));
  } catch (const std::exception& error) {
    throw Napi::Error::New(info.Env(), error.what());
  }
}

Napi::Value ScampServer::CompleteSavesForShutdown(const Napi::CallbackInfo& info)
{
  try {
    if (info.Length() != 1 || !info[0].IsNumber()) {
      throw std::invalid_argument("Expected one numeric timeoutMs");
    }
    const double timeoutMs = info[0].As<Napi::Number>().DoubleValue();
    if (!std::isfinite(timeoutMs) || std::trunc(timeoutMs) != timeoutMs ||
        timeoutMs < 1 || timeoutMs > 30000) {
      throw std::invalid_argument("timeoutMs must be an integer from 1 to 30000");
    }

    const auto completed = partOne->worldState.CompleteSavesForShutdown(
      static_cast<uint32_t>(timeoutMs));
    auto result = Napi::Object::New(info.Env());
    // Defining own data properties avoids inherited JavaScript setters after
    // native completion. Allocation failure still leaves the world terminal.
    result.DefineProperties({
      Napi::PropertyDescriptor::Value(
        "phase", Napi::String::New(info.Env(), "writes-completed"),
        napi_enumerable),
      Napi::PropertyDescriptor::Value(
        "supportsDurableUpsert",
        Napi::Boolean::New(info.Env(), completed.supportsDurableUpsert),
        napi_enumerable),
    });
    return result;
  } catch (const std::exception& error) {
    throw Napi::Error::New(info.Env(), error.what());
  } catch (...) {
    throw Napi::Error::New(info.Env(), "Native save completion failed");
  }
}

Napi::Value ScampServer::Tick(const Napi::CallbackInfo& info)
{
  ANTIGO_CONTEXT_INIT(ctx);

  try {
    partOne->worldState.EnsureTickAllowed();
    tickEnv = info.Env();

    // The moves of one pump are relayed together (MoveRelayBatch.h,
    // Thornswood #9058); End sends what is left once the pump is empty.
    auto& moveRelays = partOne->GetMoveRelays();
    moveRelays.Begin();
    bool tickFinished = false;
    while (!tickFinished) {
      try {
        server->Tick(PartOne::HandlePacket, partOne.get());
        tickFinished = true;
      } catch (const std::exception& e) {
        logger->error("{}", e.what());
        while (antigo::HasExceptionWitness()) {
          auto w = antigo::PopExceptionWitness();
          logger->error(w.ToString());
        }
      }
    }
    try {
      moveRelays.End();
    } catch (const std::exception& e) {
      logger->error("{}", e.what());
    }

    partOne->Tick();
  } catch (const std::exception& e) {
    std::string msg = e.what();
    while (antigo::HasExceptionWitness()) {
      auto w = antigo::PopExceptionWitness();
      msg += '\n';
      msg += w.ToString();
    }
    throw Napi::Error::New(info.Env(), std::string(e.what()));
  }

  while (antigo::HasExceptionWitnessOrphan()) {
    auto w = antigo::PopExceptionWitnessOrphan();
    logger->error(w.ToString());
  }

  return info.Env().Undefined();
}

Napi::Value ScampServer::On(const Napi::CallbackInfo& info)
{
  auto on = emitter.Get("on").As<Napi::Function>();
  on.Call(emitter.Value(), { info[0], info[1] });
  return info.Env().Undefined();
}

Napi::Value ScampServer::CreateActor(const Napi::CallbackInfo& info)
{
  try {
    auto formId = NapiHelper::ExtractUInt32(info[0], "formId");
    auto pos = NapiHelper::ExtractNiPoint3(info[1], "pos");
    auto angleZ = NapiHelper::ExtractFloat(info[2], "angleZ");
    auto cellOrWorld = NapiHelper::ExtractUInt32(info[3], "cellOrWorld");

    int32_t userProfileId = -1;
    if (info[4].IsNumber()) {
      userProfileId = info[4].As<Napi::Number>().Int32Value();
    }

    uint32_t res =
      partOne->CreateActor(formId, pos, angleZ, cellOrWorld, userProfileId);
    return Napi::Number::New(info.Env(), res);
  } catch (std::exception& e) {
    throw Napi::Error::New(info.Env(), (std::string)e.what());
  }
}

Napi::Value ScampServer::SetUserActor(const Napi::CallbackInfo& info)
{
  auto userId = info[0].As<Napi::Number>().Uint32Value();
  auto actorFormId = info[1].As<Napi::Number>().Uint32Value();
  try {
    partOne->SetUserActor(userId, actorFormId);
  } catch (std::exception& e) {
    throw Napi::Error::New(info.Env(), (std::string)e.what());
  }
  return info.Env().Undefined();
}

Napi::Value ScampServer::GetUserActor(const Napi::CallbackInfo& info)
{
  auto userId = info[0].As<Napi::Number>().Uint32Value();
  try {
    return Napi::Number::New(info.Env(), partOne->GetUserActor(userId));
  } catch (std::exception& e) {
    throw Napi::Error::New(info.Env(), (std::string)e.what());
  }
  return info.Env().Undefined();
}

Napi::Value ScampServer::GetUserGuid(const Napi::CallbackInfo& info)
{
  auto userId = info[0].As<Napi::Number>().Uint32Value();
  try {
    return Napi::String::New(info.Env(), partOne->GetUserGuid(userId));
  } catch (std::exception& e) {
    throw Napi::Error::New(info.Env(), (std::string)e.what());
  }
  return info.Env().Undefined();
}

Napi::Value ScampServer::IsConnected(const Napi::CallbackInfo& info)
{
  auto userId = info[0].As<Napi::Number>().Uint32Value();
  try {
    return Napi::Boolean::New(info.Env(), partOne->IsConnected(userId));
  } catch (std::exception& e) {
    throw Napi::Error::New(info.Env(), (std::string)e.what());
  }
  return info.Env().Undefined();
}

Napi::Value ScampServer::GetActorName(const Napi::CallbackInfo& info)
{
  auto actorId = info[0].As<Napi::Number>().Uint32Value();
  try {
    return Napi::String::New(info.Env(), partOne->GetActorName(actorId));
  } catch (std::exception& e) {
    throw Napi::Error::New(info.Env(), (std::string)e.what());
  }
  return info.Env().Undefined();
}

Napi::Value ScampServer::GetActorPos(const Napi::CallbackInfo& info)
{
  auto actorId = info[0].As<Napi::Number>().Uint32Value();
  try {
    auto pos = partOne->GetActorPos(actorId);
    auto res = Napi::Array::New(info.Env(), 3);
    for (uint32_t i = 0; i < 3; ++i)
      res.Set(i, Napi::Number::New(info.Env(), pos[i]));
    return res;
  } catch (std::exception& e) {
    throw Napi::Error::New(info.Env(), (std::string)e.what());
  }
  return info.Env().Undefined();
}

Napi::Value ScampServer::GetActorCellOrWorld(const Napi::CallbackInfo& info)
{
  auto actorId = info[0].As<Napi::Number>().Uint32Value();
  try {
    return Napi::Number::New(info.Env(),
                             partOne->GetActorCellOrWorld(actorId));
  } catch (std::exception& e) {
    throw Napi::Error::New(info.Env(), (std::string)e.what());
  }
  return info.Env().Undefined();
}

Napi::Value ScampServer::DestroyActor(const Napi::CallbackInfo& info)
{
  auto actorFormId = info[0].As<Napi::Number>().Uint32Value();
  try {
    partOne->DestroyActor(actorFormId);
  } catch (std::exception& e) {
    throw Napi::Error::New(info.Env(), (std::string)e.what());
  }
  return info.Env().Undefined();
}

Napi::Value ScampServer::SetRaceMenuOpen(const Napi::CallbackInfo& info)
{
  auto formId = info[0].As<Napi::Number>().Uint32Value();
  auto open = info[1].As<Napi::Boolean>().operator bool();
  try {
    partOne->SetRaceMenuOpen(formId, open);
  } catch (std::exception& e) {
    throw Napi::Error::New(info.Env(), (std::string)e.what());
  }
  return info.Env().Undefined();
}

Napi::Value ScampServer::GetActorsByProfileId(const Napi::CallbackInfo& info)
{
  auto profileId = info[0].As<Napi::Number>().Int32Value();
  try {
    auto& actors = partOne->GetActorsByProfileId(profileId);

    auto result = Napi::Array::New(info.Env(), actors.size());
    uint32_t counter = 0;
    for (auto& ac : actors) {
      result.Set(counter, ac);
      ++counter;
    }
    return result;

  } catch (std::exception& e) {
    throw Napi::Error::New(info.Env(), (std::string)e.what());
  }
}

// The characters of this profile whose saved record could not be read at
// start, by form id. They are kept on disk as they were (Thornswood #1269), and
// the gamemode tells the person once when it makes them a new one.
Napi::Value ScampServer::GetUnreadableChangeForms(
  const Napi::CallbackInfo& info)
{
  auto profileId = info[0].As<Napi::Number>().Int32Value();
  try {
    auto formIds =
      partOne->worldState.GetUnreadableChangeFormsOfProfile(profileId);

    auto result = Napi::Array::New(info.Env(), formIds.size());
    for (size_t i = 0; i < formIds.size(); ++i) {
      result.Set(static_cast<uint32_t>(i), formIds[i]);
    }
    return result;

  } catch (std::exception& e) {
    throw Napi::Error::New(info.Env(), (std::string)e.what());
  }
}

Napi::Value ScampServer::SetEnabled(const Napi::CallbackInfo& info)
{
  auto actorFormId = info[0].As<Napi::Number>().Uint32Value();
  auto enabled = static_cast<bool>(info[1].As<Napi::Boolean>());
  try {
    partOne->SetEnabled(actorFormId, enabled);
  } catch (std::exception& e) {
    throw Napi::Error::New(info.Env(), (std::string)e.what());
  }
  return info.Env().Undefined();
}

Napi::Value ScampServer::SendCustomPacket(const Napi::CallbackInfo& info)
{
  auto userId = info[0].As<Napi::Number>().Uint32Value();
  auto string = info[1].As<Napi::String>().operator std::string();
  try {
    partOne->SendCustomPacket(userId, string);
  } catch (std::exception& e) {
    throw Napi::Error::New(info.Env(), (std::string)e.what());
  }
  return info.Env().Undefined();
}

Napi::Value ScampServer::CreateBot(const Napi::CallbackInfo& info)
{
  if (!this->serverMock) {
    throw Napi::Error::New(info.Env(), "Bad serverMock");
  }
  auto serverCombined =
    std::dynamic_pointer_cast<Networking::ServerCombined>(this->server);
  if (!serverCombined) {
    throw Napi::Error::New(
      info.Env(),
      "Expected server to be instance of Networking::ServerCombined");
  }

  auto pair = this->serverMock->CreateClient();
  auto bot = std::make_shared<Bot>(pair.first);

  auto jBot = Napi::Object::New(info.Env());

  jBot.Set(
    "getUserId",
    Napi::Function::New(
      info.Env(), [bot, pair, serverCombined](const Napi::CallbackInfo& info) {
        try {
          Networking::UserId realUserId = pair.second;
          return Napi::Number::New(
            info.Env(),
            serverCombined->GetCombinedUserId(kMockServerIdx, realUserId));
        } catch (std::exception& e) {
          throw Napi::Error::New(info.Env(), std::string(e.what()));
        }
      }));

  jBot.Set(
    "destroy",
    Napi::Function::New(info.Env(), [bot](const Napi::CallbackInfo& info) {
      try {
        bot->Destroy();
        return info.Env().Undefined();
      } catch (std::exception& e) {
        throw Napi::Error::New(info.Env(), std::string(e.what()));
      }
    }));
  jBot.Set(
    "send",
    Napi::Function::New(info.Env(), [bot](const Napi::CallbackInfo& info) {
      try {
        auto argument = info[0];
        if (argument.IsTypedArray()) {
          auto arr = argument.As<Napi::Uint8Array>();
          size_t n = arr.ByteLength();
          char* data = reinterpret_cast<char*>(arr.Data());
          std::string s(data, n);
          bot->Send(s);
        } else {
          auto standardJson =
            info.Env().Global().Get("JSON").As<Napi::Object>();
          auto stringify = standardJson.Get("stringify").As<Napi::Function>();
          std::string s;
          s += Networking::MinPacketId;
          s += static_cast<std::string>(
            stringify.Call({ info[0] }).As<Napi::String>());
          bot->Send(s);
        }

        // Memory leak fix
        // TODO: Provide tick API
        bot->Tick();

        return info.Env().Undefined();
      } catch (std::exception& e) {
        throw Napi::Error::New(info.Env(), std::string(e.what()));
      }
    }));

  return jBot;
}

Napi::Value ScampServer::GetUserByActor(const Napi::CallbackInfo& info)
{
  auto formId = info[0].As<Napi::Number>().Uint32Value();
  try {
    return Napi::Number::New(info.Env(), partOne->GetUserByActor(formId));
  } catch (std::exception& e) {
    throw Napi::Error::New(info.Env(), (std::string)e.what());
  }
  return info.Env().Undefined();
}

Napi::Value ScampServer::GetUserIp(const Napi::CallbackInfo& info)
{
  try {
    auto userId = info[0].As<Napi::Number>().Uint32Value();
    return Napi::String::New(info.Env(), server->GetIp(userId));
  } catch (std::exception& e) {
    throw Napi::Error::New(info.Env(), std::string(e.what()));
  }
}

// Thornswood #5053: what one connection did, for the gamemode's minute line.
Napi::Value ScampServer::GetConnectionStats(const Napi::CallbackInfo& info)
{
  try {
    auto userId = info[0].As<Napi::Number>().Uint32Value();
    const auto s = server->GetConnectionStats(userId);
    auto env = info.Env();
    auto out = Napi::Object::New(env);
    out.Set("lastPingMs", Napi::Number::New(env, s.lastPingMs));
    out.Set("averagePingMs", Napi::Number::New(env, s.averagePingMs));
    out.Set("lowestPingMs", Napi::Number::New(env, s.lowestPingMs));
    out.Set("bytesSent",
            Napi::Number::New(env, static_cast<double>(s.bytesSent)));
    out.Set("bytesResent",
            Napi::Number::New(env, static_cast<double>(s.bytesResent)));
    out.Set("bytesReceived",
            Napi::Number::New(env, static_cast<double>(s.bytesReceived)));
    out.Set("messagesWaiting", Napi::Number::New(env, s.messagesWaiting));
    out.Set("messagesToResend", Napi::Number::New(env, s.messagesToResend));
    out.Set("packetLoss", Napi::Number::New(env, s.packetLoss));
    out.Set("limitedByCongestion",
            Napi::Boolean::New(env, s.limitedByCongestion));
    // THORNSWOOD PATCH (Thornswood #6253). Since this connection opened:
    // CreateActor messages sent to it, and plugin references left out because
    // its own plugins already place them so. See PartOne's onSubscribe.
    uint64_t createsSent = 0, placedAsPluginsNotSent = 0;
    auto& userInfo = partOne->serverState.userInfo;
    if (userId < userInfo.size() && userInfo[userId]) {
      createsSent = userInfo[userId]->createsSent;
      placedAsPluginsNotSent = userInfo[userId]->placedAsPluginsNotSent;
    }
    out.Set("createsSent",
            Napi::Number::New(env, static_cast<double>(createsSent)));
    out.Set(
      "placedAsPluginsNotSent",
      Napi::Number::New(env, static_cast<double>(placedAsPluginsNotSent)));
    return out;
  } catch (std::exception& e) {
    throw Napi::Error::New(info.Env(), std::string(e.what()));
  }
}

Napi::Value ScampServer::Kick(const Napi::CallbackInfo& info)
{
  try {
    auto userId = info[0].As<Napi::Number>().Uint32Value();
    server->CloseConnection(userId);
  } catch (std::exception& e) {
    throw Napi::Error::New(info.Env(), std::string(e.what()));
  }
  return info.Env().Undefined();
}

Napi::Value ScampServer::GetLocalizedString(const Napi::CallbackInfo& info)
{
  try {
    auto translatedString = info.Env().Undefined();

    auto globalRecordId = NapiHelper::ExtractUInt32(info[0], "globalRecordId");

    std::string language = defaultLanguage;
    if (info.Length() >= 2 && info[1].IsString()) {
      language = info[1].As<Napi::String>().Utf8Value();
    }

    if (language.empty()) {
      return translatedString;
    }

    auto it = localizationProviders.find(language);
    if (it == localizationProviders.end()) {
      if (serverSettings["dataDir"].is_null()) {
        return translatedString;
      }
      auto provider = std::make_shared<LocalizationProvider>(
        serverSettings["dataDir"], language);

      if (provider->IsEmpty()) {
        if (!cachedAvailableLanguages) {
          cachedAvailableLanguages =
            LocalizationProvider::GetAvailableLanguages(
              serverSettings["dataDir"]);
        }
        std::string availableStr;
        for (auto& lang : *cachedAvailableLanguages) {
          if (!availableStr.empty()) {
            availableStr += ", ";
          }
          availableStr += lang;
        }
        spdlog::warn(
          "getLocalizedString: language '{}' has no strings loaded. "
          "Available languages on disk: [{}]. "
          "Falling back to default language '{}'.",
          language, availableStr, defaultLanguage);
        language = defaultLanguage;
        it = localizationProviders.find(language);
        if (it == localizationProviders.end()) {
          return translatedString;
        }
      } else {
        localizationProviders[language] = provider;
        it = localizationProviders.find(language);
      }
    }

    auto& localizationProvider = it->second;

    auto lookupRes =
      partOne->GetEspm().GetBrowser().LookupById(globalRecordId);

    if (!lookupRes.rec) {
      return translatedString;
    }

    auto& cache = partOne->worldState.GetEspmCache();

    espm::IterateFields_(
      lookupRes.rec,
      [&](const char* type, uint32_t size, const char* data) {
        if (std::string(type, 4) != "FULL" || size != 4) {
          return;
        }

        auto stringId = *reinterpret_cast<const uint32_t*>(data);
        if (!serverSettings["loadOrder"].is_array()) {
          return;
        }

        for (size_t i = 0; i < serverSettings["loadOrder"].size(); ++i) {
          if (i != lookupRes.fileIdx) {
            continue;
          }

          std::filesystem::path loadOrderElement =
            static_cast<std::string>(serverSettings["loadOrder"][i]);

          auto fileNameFull = loadOrderElement.filename().string();
          auto fileNameWithoutExt =
            fileNameFull.substr(0, fileNameFull.find_last_of("."));

          std::transform(fileNameWithoutExt.begin(), fileNameWithoutExt.end(),
                         fileNameWithoutExt.begin(),
                         [](unsigned char c) { return std::tolower(c); });

          translatedString = Napi::String::New(
            info.Env(),
            localizationProvider->Get(fileNameWithoutExt, stringId));
        }
      },
      cache);

    return translatedString;
  } catch (std::exception& e) {
    throw Napi::Error::New(info.Env(), std::string(e.what()));
  }
}

Napi::Value ScampServer::GetServerSettings(const Napi::CallbackInfo& info)
{
  try {
    if (parsedServerSettings.IsEmpty()) {
      parsedServerSettings =
        Napi::Persistent(NapiHelper::ParseJson(info.Env(), serverSettings));
    }
    return parsedServerSettings.Value();
  } catch (std::exception& e) {
    throw Napi::Error::New(info.Env(), std::string(e.what()));
  }
}

Napi::Value ScampServer::Clear(const Napi::CallbackInfo& info)
{
  try {
    gamemodeApiState = GamemodeApi::State();
    npcAIProfiles.clear();
    partOne->NotifyGamemodeApiStateChanged(gamemodeApiState);
  } catch (std::exception& e) {
    throw Napi::Error::New(info.Env(), (std::string)e.what());
  }
  return info.Env().Undefined();
}

Napi::Value ScampServer::MakeProperty(const Napi::CallbackInfo& info)
{
  try {
    static const auto kAlphabet = GetPropertyAlphabet();
    static const std::pair<size_t, size_t> kMinMaxSize = { 1, 128 };
    auto isUnique = [this](const std::string& s) {
      return gamemodeApiState.createdProperties.count(s) == 0;
    };
    auto propertyName = NapiHelper::ExtractString(
      info[0], "propertyName", kAlphabet, kMinMaxSize, isUnique);

    GamemodeApi::PropertyInfo propertyInfo;

    auto options = NapiHelper::ExtractObject(info[1], "options");

    std::vector<std::pair<std::string, bool*>> booleans{
      { "isVisibleByOwner", &propertyInfo.isVisibleByOwner },
      { "isVisibleByNeighbors", &propertyInfo.isVisibleByNeighbors }
    };
    for (auto [optionName, ptr] : booleans) {
      std::string argName = "options." + optionName;
      auto v = NapiHelper::ExtractBoolean(options.Get(optionName.data()),
                                          argName.data());
      *ptr = static_cast<bool>(v);
    }

    std::vector<std::pair<std::string, std::string*>> strings{
      { "updateNeighbor", &propertyInfo.updateNeighbor },
      { "updateOwner", &propertyInfo.updateOwner }
    };
    for (auto [optionName, ptr] : strings) {
      std::string argName = "options." + optionName;
      static const std::pair<size_t, size_t> kMinMaxSize = { 0, 100 * 1024 };
      auto v =
        NapiHelper::ExtractString(options.Get(optionName.data()),
                                  argName.data(), std::nullopt, kMinMaxSize);
      *ptr = static_cast<std::string>(v);
    }

    // THORNSWOOD PATCH (Thornswood #8157). options.isSession, left out for
    // false: see MpObjectReference::SetSessionPropertyValueDump. It is a
    // value for the owner's game, so it has to be one the owner sees; a
    // hidden value for one session is the gamemode's to hold in memory.
    auto isSession = options.Get("isSession");
    if (!isSession.IsUndefined()) {
      propertyInfo.isSession = static_cast<bool>(
        NapiHelper::ExtractBoolean(isSession, "options.isSession"));
    }
    if (propertyInfo.isSession && !propertyInfo.isVisibleByOwner) {
      throw std::runtime_error("Property '" + propertyName +
                               "' is a session property, so its owner has to "
                               "see it (options.isVisibleByOwner)");
    }

    gamemodeApiState.createdProperties[propertyName] = propertyInfo;
    partOne->NotifyGamemodeApiStateChanged(gamemodeApiState);

    // ONE SHOT, 23 Dec 2026, deleted in the next release (Thornswood #8157):
    // see PartOne::ForgetSavedValuesOf.
    if (propertyInfo.isSession) {
      partOne->ForgetSavedValuesOf(propertyName);
    }

    return info.Env().Undefined();
  } catch (std::exception& e) {
    throw Napi::Error::New(info.Env(), std::string(e.what()));
  }
}

Napi::Value ScampServer::MakeEventSource(const Napi::CallbackInfo& info)
{
  try {
    static const auto kAlphabet = GetPropertyAlphabet();
    static const std::pair<size_t, size_t> kMinMaxSizeEventName = { 1, 128 };
    auto isUnique = [this](const std::string& s) {
      return gamemodeApiState.createdEventSources.count(s) == 0;
    };
    auto eventName = NapiHelper::ExtractString(info[0], "eventName", kAlphabet,
                                               kMinMaxSizeEventName);

    static const std::pair<size_t, size_t> kMinMaxSizeFunctionBody = {
      0, 100 * 1024
    };
    auto functionBody = NapiHelper::ExtractString(
      info[1], "functionBody", std::nullopt, kMinMaxSizeFunctionBody);
    gamemodeApiState.createdEventSources[eventName] = { functionBody };
    partOne->NotifyGamemodeApiStateChanged(gamemodeApiState);
    return info.Env().Undefined();
  } catch (std::exception& e) {
    throw Napi::Error::New(info.Env(), std::string(e.what()));
  }
}

Napi::Value ScampServer::Get(const Napi::CallbackInfo& info)
{
  ANTIGO_CONTEXT_INIT(ctx);

  try {
    auto formId = NapiHelper::ExtractUInt32(info[0], "formId");
    auto propertyName = NapiHelper::ExtractString(info[1], "propertyName");

    ctx.AddUnsigned(formId);
    ctx.AddLambdaWithOwned([propertyName]() { return propertyName; });

    static auto g_standardPropertyBindings =
      PropertyBindingFactory().CreateStandardPropertyBindings();

    auto it = g_standardPropertyBindings.find(propertyName);
    if (it != g_standardPropertyBindings.end()) {
      auto res = it->second->Get(info.Env(), *this, formId);
      if (spdlog::should_log(spdlog::level::trace)) {
        spdlog::trace("ScampServer::Get {:x} - {}={} (native property)",
                      formId, propertyName,
                      static_cast<std::string>(res.ToString()));
      }
      return res;
    } else {
      auto res = PropertyBindingFactory()
                   .CreateCustomPropertyBinding(propertyName)
                   ->Get(info.Env(), *this, formId);
      if (spdlog::should_log(spdlog::level::trace)) {
        spdlog::trace("ScampServer::Get {:x} - {}={} (custom property)",
                      formId, propertyName,
                      static_cast<std::string>(res.ToString()));
      }
      return res;
    }

  } catch (std::exception& e) {
    throw Napi::Error::New(info.Env(), std::string(e.what()));
  }
}

Napi::Value ScampServer::Set(const Napi::CallbackInfo& info)
{
  try {
    auto formId = NapiHelper::ExtractUInt32(info[0], "formId");
    auto propertyName = NapiHelper::ExtractString(info[1], "propertyName");
    auto value = info[2];

    static auto g_standardPropertyBindings =
      PropertyBindingFactory().CreateStandardPropertyBindings();

    auto it = g_standardPropertyBindings.find(propertyName);
    if (it != g_standardPropertyBindings.end()) {
      if (spdlog::should_log(spdlog::level::trace)) {
        spdlog::trace("ScampServer::Set {:x} - {}={} (native property)",
                      formId, propertyName,
                      static_cast<std::string>(value.ToString()));
      }
      it->second->Set(info.Env(), *this, formId, value);
    } else {
      if (spdlog::should_log(spdlog::level::trace)) {
        spdlog::trace("ScampServer::Set {:x} - {}={} (custom property)",
                      formId, propertyName,
                      static_cast<std::string>(value.ToString()));
      }
      PropertyBindingFactory()
        .CreateCustomPropertyBinding(propertyName)
        ->Set(info.Env(), *this, formId, value);
    }

    return info.Env().Undefined();
  } catch (std::exception& e) {
    throw Napi::Error::New(info.Env(), std::string(e.what()));
  }
}

Napi::Value ScampServer::Place(const Napi::CallbackInfo& info)
{
  try {
    auto globalRecordId = NapiHelper::ExtractUInt32(info[0], "globalRecordId");
    auto akFormToPlace =
      partOne->GetEspm().GetBrowser().LookupById(globalRecordId);
    if (!akFormToPlace.rec) {
      std::stringstream ss;
      ss << std::hex << "Bad record Id " << globalRecordId;
      throw std::runtime_error(ss.str());
    }

    std::string type = akFormToPlace.rec->GetType().ToString();

    LocationalData locationalData = { { 0, 0, 0 },
                                      { 0, 0, 0 },
                                      FormDesc::Tamriel() };
    FormCallbacks callbacks = partOne->CreateFormCallbacks();

    std::unique_ptr<MpObjectReference> newRefr;
    if (akFormToPlace.rec->GetType() == "NPC_") {
      auto actor = new MpActor(locationalData, callbacks, globalRecordId);
      newRefr.reset(actor);
    } else {
      newRefr.reset(new MpObjectReference(locationalData, callbacks,
                                          globalRecordId, type));
    }

    auto worldState = &partOne->worldState;
    auto newRefrId = worldState->GenerateFormId();
    worldState->AddForm(std::move(newRefr), newRefrId);

    auto& refr = worldState->GetFormAt<MpObjectReference>(newRefrId);
    refr.ForceSubscriptionsUpdate();

    return Napi::Number::New(info.Env(), refr.GetFormId());
  } catch (std::exception& e) {
    throw Napi::Error::New(info.Env(), std::string(e.what()));
  }
}

namespace {
std::string FurniturePlacementMarker(const Napi::Value& input)
{
  auto marker = NapiHelper::ExtractString(
    input, "placementMarker", "0123456789abcdef-", { 36, 36 });
  for (size_t i = 0; i < marker.size(); ++i) {
    const bool separator = i == 8 || i == 13 || i == 18 || i == 23;
    if (separator != (marker[i] == '-')) {
      throw std::runtime_error("Invalid furniture placement marker");
    }
  }
  return marker;
}
}

Napi::Value ScampServer::PlaceDisabledFurniture(const Napi::CallbackInfo& info)
{
  try {
    const auto baseId = NapiHelper::ExtractUInt32(info[0], "baseId");
    const auto marker = FurniturePlacementMarker(info[1]);

    const auto property = gamemodeApiState.createdProperties.find(
      MpObjectReference::kFurniturePlacementMarker);
    if (property == gamemodeApiState.createdProperties.end() ||
        property->second.isVisibleByOwner ||
        property->second.isVisibleByNeighbors) {
      throw std::runtime_error(
        "Furniture placement requires a registered hidden marker property");
    }
    const auto base = partOne->GetEspm().GetBrowser().LookupById(baseId);
    if (!base.rec) {
      throw std::runtime_error("Furniture placement requires a furniture base");
    }
    const auto type = base.rec->GetType().ToString();
    if (type != "FURN" && type != "CONT" && type != "STAT") {
      throw std::runtime_error("Furniture placement requires a furniture base");
    }
    auto& world = partOne->worldState;
    if (const auto existing = world.FindFurniturePlacement(baseId, marker)) {
      return Napi::Number::New(info.Env(), existing);
    }

    const LocationalData origin = { { 0, 0, 0 }, { 0, 0, 0 },
                                    FormDesc::Tamriel() };
    auto reference = std::make_unique<MpObjectReference>(
      origin, partOne->CreateFormCallbacks(), baseId, type);
    reference->PrepareFurniturePlacement(marker);
    const auto id = world.GenerateFormId();
    world.AddForm(std::move(reference), id);
    return Napi::Number::New(info.Env(), id);
  } catch (const std::exception& error) {
    throw Napi::Error::New(info.Env(), error.what());
  }
}

namespace {
bool IsApprovedFerryBase(WorldState& world, uint32_t baseId)
{
  const auto base = world.GetEspm().GetBrowser().LookupById(baseId);
  if (!base.rec || base.rec->GetType() != "STAT") return false;
  const auto desc = FormDesc::FromFormId(baseId, world.espmFiles);
  const char* editorId = base.rec->GetEditorId(world.GetEspmCache());
  return editorId && FerryDeckPose::ApprovedBase(desc.file, desc.shortFormId, editorId);
}
}

Napi::Value ScampServer::CanPlaceFerryDeck(const Napi::CallbackInfo& info)
{
  try {
    const auto baseId = NapiHelper::ExtractUInt32(info[0], "baseId");
    return Napi::Boolean::New(info.Env(), IsApprovedFerryBase(partOne->worldState, baseId));
  } catch (const std::exception& error) {
    throw Napi::Error::New(info.Env(), error.what());
  }
}

Napi::Value ScampServer::PlaceFerryDeck(const Napi::CallbackInfo& info)
{
  try {
    const auto baseId = NapiHelper::ExtractUInt32(info[0], "baseId");
    const auto marker = FurniturePlacementMarker(info[1]);
    const auto location = FormDesc::FromString(NapiHelper::ExtractString(info[2], "world"));
    const auto pos = NapiHelper::ExtractNiPoint3(info[3], "position");
    const auto yaw = NapiHelper::ExtractFloat(info[4], "yaw");
    auto& world = partOne->worldState;
    const auto property = gamemodeApiState.createdProperties.find(MpObjectReference::kFerryDeckMarker);
    if (property == gamemodeApiState.createdProperties.end() ||
        property->second.isVisibleByOwner || property->second.isVisibleByNeighbors ||
        property->second.isSession) {
      throw std::runtime_error("Ferry decks require a registered hidden identity property");
    }
    const auto& browser = partOne->GetEspm().GetBrowser();
    const auto worldRecord = browser.LookupById(location.ToFormId(world.espmFiles));
    if (!IsApprovedFerryBase(world, baseId) ||
        !worldRecord.rec || worldRecord.rec->GetType() != "WRLD" ||
        !FerryDeckPose::ValidPosition(pos) || !FerryDeckPose::ValidYaw(yaw)) {
      throw std::invalid_argument("Ferry placement requires an authored exterior deck");
    }
    if (const auto existing = world.FindFerryDeck(baseId, marker)) {
      const auto& deck = world.GetFormAt<MpObjectReference>(existing);
      if (deck.GetCellOrWorld() != location) {
        throw std::runtime_error("Ferry deck identity belongs to another world");
      }
      return Napi::Number::New(info.Env(), existing);
    }
    const LocationalData initial{ pos, { 0, 0, yaw }, location };
    auto deck = std::make_unique<MpObjectReference>(initial,
      partOne->CreateFormCallbacks(), baseId, "STAT");
    deck->PrepareFerryDeck(marker);
    const auto id = world.GenerateFormId();
    world.AddForm(std::move(deck), id);
    return Napi::Number::New(info.Env(), id);
  } catch (const std::exception& error) {
    throw Napi::Error::New(info.Env(), error.what());
  }
}

Napi::Value ScampServer::MoveFerryDeck(const Napi::CallbackInfo& info)
{
  try {
    const auto id = NapiHelper::ExtractUInt32(info[0], "deckId");
    const auto marker = FurniturePlacementMarker(info[1]);
    const auto pos = NapiHelper::ExtractNiPoint3(info[2], "position");
    const auto yaw = NapiHelper::ExtractFloat(info[3], "yaw");
    auto& deck = partOne->worldState.GetFormAt<MpObjectReference>(id);
    deck.MoveFerryDeck(marker, pos, yaw);
    return info.Env().Undefined();
  } catch (const std::exception& error) {
    throw Napi::Error::New(info.Env(), error.what());
  }
}

// Move the boat and eligible passengers in the same server turn. Tickets and
// the route clock are held in the gamemode. Clients cannot call this API.
Napi::Value ScampServer::CarryFerryPassengers(const Napi::CallbackInfo& info)
{
  try {
    const auto deckId = NapiHelper::ExtractUInt32(info[0], "deckId");
    const auto marker = FurniturePlacementMarker(info[1]);
    const auto pos = NapiHelper::ExtractNiPoint3(info[2], "position");
    const auto yaw = NapiHelper::ExtractFloat(info[3], "yaw");
    const auto lo = NapiHelper::ExtractNiPoint3(info[4], "minimum");
    const auto hi = NapiHelper::ExtractNiPoint3(info[5], "maximum");
    if (!info[6].IsArray()) throw std::invalid_argument("Invalid ferry passengers");
    const auto passengers = info[6].As<Napi::Array>();
    if (passengers.Length() > 64) throw std::invalid_argument("Too many ferry passengers");
    auto& world = partOne->worldState;
    auto& deck = world.GetFormAt<MpObjectReference>(deckId);
    if (!deck.IsFerryDeck(marker) || deck.IsDisabled() || !FerryDeckPose::ValidPosition(pos) ||
        !FerryDeckPose::ValidYaw(yaw) || (pos - deck.GetPos()).SqrLength() > 1024.f * 1024.f) {
      throw std::invalid_argument("Invalid active ferry deck movement");
    }
    std::vector<std::pair<MpActor*, NiPoint3>> moves;
    std::set<uint32_t> seen;
    for (uint32_t i = 0; i < passengers.Length(); ++i) {
      auto row = passengers.Get(i);
      if (!row.IsObject()) throw std::invalid_argument("Invalid ferry passenger");
      const auto obj = row.As<Napi::Object>();
      const auto actorId = NapiHelper::ExtractUInt32(obj.Get("actorId"), "actorId");
      const auto runtime = NapiHelper::ExtractString(obj.Get("runtimeIdentity"), "runtimeIdentity", "0123456789", {1,20});
      if (!seen.insert(actorId).second) throw std::invalid_argument("Duplicate ferry passenger");
      const auto ref = world.LookupFormByIdNoLoad(actorId);
      auto* actor = ref ? ref->AsActor() : nullptr;
      if (!actor || !actor->IsCreatedAsPlayer() || actor->GetProfileId() < 0 ||
          actor->IsDead() || actor->IsDisabled() || actor->IsDeleted() || actor->IsRaceMenuOpen() ||
          actor->GetUserId() == Networking::InvalidUserId ||
          !actor->HasRuntimeIdentity(actor->GetRuntimeIdentity()) ||
          std::to_string(actor->GetRuntimeIdentity()) != runtime ||
          actor->GetCellOrWorld() != deck.GetCellOrWorld() || partOne->mounts.IsMounted(actorId)) continue;
      const auto moved = FerryDeckPose::CarryPosition(actor->GetPos(), deck.GetPos(),
        deck.GetAngle().z, pos, yaw, lo, hi);
      if (moved && (*moved - actor->GetPos()).Length() <= 4096.f) moves.emplace_back(actor, *moved);
    }
    deck.MoveFerryDeck(marker, pos, yaw);
    auto carried = Napi::Array::New(info.Env(), moves.size());
    uint32_t index = 0;
    for (auto& [actor, position] : moves) {
      actor->CarryWithFerry(position);
      carried.Set(index++, Napi::Number::New(info.Env(), actor->GetFormId()));
    }
    return carried;
  } catch (const std::exception& error) {
    throw Napi::Error::New(info.Env(), error.what());
  }
}

Napi::Value ScampServer::RetireFerryDeck(const Napi::CallbackInfo& info)
{
  try {
    const auto id = NapiHelper::ExtractUInt32(info[0], "deckId");
    const auto marker = FurniturePlacementMarker(info[1]);
    auto& deck = partOne->worldState.GetFormAt<MpObjectReference>(id);
    if (!deck.IsFerryDeck(marker)) throw std::invalid_argument("Invalid ferry deck identity");
    deck.Disable();
    deck.Delete();
    return info.Env().Undefined();
  } catch (const std::exception& error) {
    throw Napi::Error::New(info.Env(), error.what());
  }
}

Napi::Value ScampServer::CleanupFerryDecks(const Napi::CallbackInfo& info)
{
  try {
    const auto prefix = NapiHelper::ExtractString(info[0], "markerPrefix", "0123456789abcdef-", {34,34});
    FurniturePlacementMarker(Napi::String::New(info.Env(), prefix + "00"));
    partOne->worldState.CleanupFerryDecks(prefix);
    return info.Env().Undefined();
  } catch (const std::exception& error) {
    throw Napi::Error::New(info.Env(), error.what());
  }
}

// Read-only carrier projection for a specific live rider of a trusted deck.
// Ticket membership remains in the gamemode; nobody is transported by this API.
Napi::Value ScampServer::ProjectFerryPassenger(const Napi::CallbackInfo& info)
{
  try {
    const auto deckId = NapiHelper::ExtractUInt32(info[0], "deckId");
    const auto marker = FurniturePlacementMarker(info[1]);
    const auto actorId = NapiHelper::ExtractUInt32(info[2], "actorId");
    const auto runtime = NapiHelper::ExtractString(info[3], "runtimeIdentity", "0123456789", {1,20});
    const auto pos = NapiHelper::ExtractNiPoint3(info[4], "nextDeckPosition");
    const auto yaw = NapiHelper::ExtractFloat(info[5], "nextDeckYaw");
    const auto minLocal = NapiHelper::ExtractNiPoint3(info[6], "deckLocalMinimum");
    const auto maxLocal = NapiHelper::ExtractNiPoint3(info[7], "deckLocalMaximum");
    auto& world = partOne->worldState;
    const auto& deckForm = world.LookupFormByIdNoLoad(deckId);
    const auto& riderForm = world.LookupFormByIdNoLoad(actorId);
    const auto* deck = deckForm ? deckForm->AsObjectReference() : nullptr;
    const auto* rider = riderForm ? riderForm->AsActor() : nullptr;
    if (!deck || !rider || !deck->IsFerryDeck(marker) || deck->IsDisabled() ||
        !rider->IsCreatedAsPlayer() || rider->GetProfileId() < 0 || rider->IsDead() ||
        rider->IsDisabled() || rider->IsDeleted() || rider->IsRaceMenuOpen() ||
        rider->GetUserId() == Networking::InvalidUserId ||
        !rider->HasRuntimeIdentity(rider->GetRuntimeIdentity()) ||
        std::to_string(rider->GetRuntimeIdentity()) != runtime ||
        !FerryDeckPose::ValidPosition(pos) || !FerryDeckPose::ValidYaw(yaw) ||
        rider->GetCellOrWorld() != deck->GetCellOrWorld() ||
        (pos - deck->GetPos()).SqrLength() > 1024.f * 1024.f) {
      return info.Env().Null();
    }
    const auto carried = FerryDeckPose::CarryPosition(rider->GetPos(), deck->GetPos(),
      deck->GetAngle().z, pos, yaw, minLocal, maxLocal);
    if (!carried) return info.Env().Null();
    auto result = Napi::Array::New(info.Env(), 3);
    for (uint32_t i = 0; i < 3; ++i) {
      result.Set(i, Napi::Number::New(info.Env(), (*carried)[i]));
    }
    return result;
  } catch (const std::exception& error) {
    throw Napi::Error::New(info.Env(), error.what());
  }
}

Napi::Value ScampServer::LookupEspmRecordById(const Napi::CallbackInfo& info)
{
  try {
    auto globalRecordId = NapiHelper::ExtractUInt32(info[0], "globalRecordId");

    auto espmLookupResult = Napi::Object::New(info.Env());

    auto lookupRes =
      partOne->GetEspm().GetBrowser().LookupById(globalRecordId);
    if (lookupRes.rec) {
      // Thornswood #9718. The gamemode keeps the geometry it needs. Both
      // the fields and editor ID below are copied into JS before we return.
      // The later ID mapper uses the plugin, never the unpacked fields.
      std::optional<espm::CompressedFieldsCache> meshFields;
      auto& cache = lookupRes.rec->GetType() == "NAVM"
        ? meshFields.emplace()
        : partOne->worldState.GetEspmCache();

      std::vector<Napi::Value> fields;
      espm::IterateFields_(
        lookupRes.rec,
        [&](const char* type, uint32_t size, const char* data) {
          auto uint8arr = Napi::Uint8Array::New(info.Env(), size);
          memcpy(uint8arr.Data(), data, size);

          auto field = Napi::Object::New(info.Env());
          field.Set("type",
                    Napi::String::New(info.Env(), std::string(type, 4)));
          field.Set("data", uint8arr);
          fields.push_back(field);
        },
        cache);
      auto fieldsArray = Napi::Array::New(info.Env(), fields.size());
      for (size_t i = 0; i < fields.size(); i++) {
        fieldsArray.Set(i, fields[i]);
      }

      auto id = Napi::Number::New(info.Env(), lookupRes.rec->GetId());
      auto edid =
        Napi::String::New(info.Env(), lookupRes.rec->GetEditorId(cache));
      auto type =
        Napi::String::New(info.Env(), lookupRes.rec->GetType().ToString());
      auto flags = Napi::Number::New(info.Env(), lookupRes.rec->GetFlags());

      auto record = Napi::Object::New(info.Env());
      record.Set("id", id);
      record.Set("editorId", edid);
      record.Set("type", type);
      record.Set("flags", flags);
      record.Set("fields", fieldsArray);
      if (lookupRes.rec->GetType() == "REFR") {
        const auto& browser = partOne->GetEspm().GetBrowser();
        const auto parent = espm::GetWorldOrCell(browser, lookupRes.rec);
        record.Set("parentCellOrWorldId", Napi::Number::New(info.Env(),
          parent ? lookupRes.ToGlobalId(parent) : 0));
      }
      espmLookupResult.Set("record", record);

      espmLookupResult.Set("fileIndex",
                           Napi::Number::New(info.Env(), lookupRes.fileIdx));
      const auto* header = partOne->GetEspm().GetBrowser().GetFileHeader(
        lookupRes.fileIdx);
      if (header) {
        espmLookupResult.Set("isLocalized", Napi::Boolean::New(
          info.Env(), (header->GetFlags() & 0x80) != 0));
      }

      espmLookupResult.Set(
        "toGlobalRecordId",
        Napi::Function::New(
          info.Env(), [lookupRes](const Napi::CallbackInfo& info) {
            auto localRecordId =
              NapiHelper::ExtractUInt32(info[0], "localRecordId");
            uint32_t res = lookupRes.ToGlobalId(localRecordId);
            return Napi::Number::New(info.Env(), res);
          }));
    }

    return espmLookupResult;
  } catch (std::exception& e) {
    throw Napi::Error::New(info.Env(), std::string(e.what()));
  }
}

Napi::Value ScampServer::GetNeighborsByPosition(const Napi::CallbackInfo& info)
{
  try {
    auto cellOrWorldDesc = FormDesc::FromString(
      NapiHelper::ExtractString(info[0], "cellOrWorldDesc"));
    auto pos = NapiHelper::ExtractNiPoint3(info[1], "pos");

    auto cellX = static_cast<int32_t>(pos[0] / 4096);
    auto cellY = static_cast<int32_t>(pos[1] / 4096);
    auto& refs = partOne->worldState.GetNeighborsByPosition(
      cellOrWorldDesc.ToFormId(partOne->worldState.espmFiles), cellX, cellY);

    // THORNSWOOD PATCH (#529): the array is made at its full length, so it is
    // filled by index. Appending at arr.Length() put every id after as many
    // empty slots as there were ids.
    Napi::Array arr = Napi::Array::New(info.Env(), refs.size());
    uint32_t i = 0;
    for (auto ref : refs) {
      arr.Set(i++, Napi::Number::New(info.Env(), ref->GetFormId()));
    }
    return arr;
  } catch (std::exception& e) {
    throw Napi::Error::New(info.Env(), std::string(e.what()));
  }
}

Napi::Value ScampServer::LoadNpcBatch(const Napi::CallbackInfo& info)
{
  try {
    const auto cursor = NapiHelper::ExtractDouble(info[0], "cursor");
    const auto limit = NapiHelper::ExtractDouble(info[1], "limit");
    if (!std::isfinite(cursor) || cursor < 0 || cursor > UINT32_MAX ||
        cursor != std::floor(cursor) || !std::isfinite(limit) || limit < 1 ||
        limit > 128 || limit != std::floor(limit)) {
      throw std::invalid_argument("NPC batch requires an unsigned integer "
                                  "cursor and limit from 1 to 128");
    }
    auto batch = partOne->worldState.LoadNpcBatch(static_cast<size_t>(cursor),
                                                  static_cast<size_t>(limit));
    auto result = Napi::Object::New(info.Env());
    result.Set("nextCursor", Napi::Number::New(info.Env(), batch.nextCursor));
    result.Set("total", Napi::Number::New(info.Env(), batch.total));
    auto ids = Napi::Array::New(info.Env(), batch.actorIds.size());
    for (size_t i = 0; i < batch.actorIds.size(); ++i) {
      ids.Set(i, Napi::Number::New(info.Env(), batch.actorIds[i]));
    }
    result.Set("actorIds", ids);
    return result;
  } catch (std::exception& e) {
    throw Napi::Error::New(info.Env(), std::string(e.what()));
  }
}

Napi::Value ScampServer::PrepareNpcLoad(const Napi::CallbackInfo& info)
{
  try {
    EnsureNavmeshIndex();
    return Napi::Number::New(info.Env(), partOne->worldState.PrepareNpcLoad());
  } catch (const std::exception& e) {
    throw Napi::Error::New(info.Env(), e.what());
  }
}

Napi::Value ScampServer::SetNpcServerControlled(const Napi::CallbackInfo& info)
{
  try {
    auto id = NapiHelper::ExtractUInt32(info[0], "formId");
    if (!info[1].IsBoolean()) {
      throw std::invalid_argument("controlled must be boolean");
    }
    partOne->worldState.GetFormAt<MpActor>(id).SetServerControlled(
      info[1].As<Napi::Boolean>().Value());
    return info.Env().Undefined();
  } catch (const std::exception& e) {
    throw Napi::Error::New(info.Env(), e.what());
  }
}

Napi::Value ScampServer::GetRealmClock(const Napi::CallbackInfo& info)
{
  const auto& clock = partOne->worldState.gameClock;
  const auto real = GameClock::RealmClock::RealNowMs();
  auto result = Napi::Object::New(info.Env());
  result.Set("realMs", static_cast<double>(real));
  result.Set("gameMs", static_cast<double>(clock.AtRealMs(real)));
  result.Set("rate", clock.Get().rate);
  return result;
}

Napi::Value ScampServer::SetRealmClock(const Napi::CallbackInfo& info)
{
  try {
    if (info.Length() != 3 || !info[0].IsNumber() || !info[1].IsNumber() || !info[2].IsNumber())
      throw std::invalid_argument("Realm clock requires real/game milliseconds and a rate");
    const auto real = info[0].As<Napi::Number>().DoubleValue();
    const auto game = info[1].As<Napi::Number>().DoubleValue();
    const auto rate = info[2].As<Napi::Number>().DoubleValue();
    if (!std::isfinite(real) || !std::isfinite(game) || !std::isfinite(rate) ||
        std::trunc(real) != real || std::trunc(game) != game || std::trunc(rate) != rate ||
        real < 0 || real > GameClock::RealmClock::kMaxAnchorMs ||
        game < 0 || game > GameClock::RealmClock::kMaxAnchorMs || rate < 1 || rate > 60)
      throw std::invalid_argument("Invalid realm clock numbers");
    partOne->SetRealmClock({static_cast<int64_t>(real), static_cast<int64_t>(game), static_cast<uint32_t>(rate)});
    return info.Env().Undefined();
  } catch(const std::exception& error) {
    throw Napi::Error::New(info.Env(), error.what());
  }
}

Napi::Value ScampServer::SetNpcDifficultyTier(const Napi::CallbackInfo& info)
{
  try {
    const auto id = NapiHelper::ExtractUInt32(info[0], "formId");
    const auto tier = NapiHelper::ExtractDouble(info[1], "tier");
    if (!std::isfinite(tier) || std::floor(tier) != tier || tier < 0 ||
        tier > MpActor::kMaxNpcDifficultyTier)
      throw std::invalid_argument("tier must be an integer from 0 to 5");
    partOne->worldState.GetFormAt<MpActor>(id).SetNpcDifficultyTier(static_cast<int>(tier));
    return info.Env().Undefined();
  } catch (const std::exception& e) {
    throw Napi::Error::New(info.Env(), e.what());
  }
}

Napi::Value ScampServer::UpdateNpcMovement(const Napi::CallbackInfo& info)
{
  try {
    auto id = NapiHelper::ExtractUInt32(info[0], "formId");
    auto pos = NapiHelper::ExtractNiPoint3(info[1], "pos");
    auto angle = NapiHelper::ExtractNiPoint3(info[2], "angle");
    auto speed = NapiHelper::ExtractDouble(info[3], "speed");
    // Thornswood #10552. The way it moves, from the way it faces.
    const auto direction =
      info[4].IsNumber() ? NapiHelper::ExtractDouble(info[4], "direction") : 0.;
    // No faster than the NPC's run: MpActor::UpdateServerMovement (#7312).
    if (!std::isfinite(speed) || speed < 0) {
      throw std::invalid_argument("speed must be finite and not negative");
    }
    if (partOne->mounts.HoldsHorse(id)) return info.Env().Undefined();
    partOne->worldState.GetFormAt<MpActor>(id).UpdateServerMovement(
      pos, angle, static_cast<float>(speed), static_cast<float>(direction));
    return info.Env().Undefined();
  } catch (const std::exception& e) {
    throw Napi::Error::New(info.Env(), e.what());
  }
}

// Thornswood #7312. Puts a server NPC's weapon away when its fight ends.
Napi::Value ScampServer::SheatheNpcWeapon(const Napi::CallbackInfo& info)
{
  try {
    const auto id = NapiHelper::ExtractUInt32(info[0], "formId");
    partOne->worldState.GetFormAt<MpActor>(id).SheatheServerWeapon();
    return info.Env().Undefined();
  } catch (const std::exception& e) {
    throw Napi::Error::New(info.Env(), e.what());
  }
}

// Thornswood #9034. Sits, lays or sets a server NPC to work in every game:
// MpActor::PlayServerIdle.
Napi::Value ScampServer::PlayNpcIdle(const Napi::CallbackInfo& info)
{
  try {
    const auto id = NapiHelper::ExtractUInt32(info[0], "formId");
    const auto name = NapiHelper::ExtractString(info[1], "animEventName");
    partOne->worldState.GetFormAt<MpActor>(id).PlayServerIdle(name);
    return info.Env().Undefined();
  } catch (const std::exception& e) {
    throw Napi::Error::New(info.Env(), e.what());
  }
}

Napi::Value ScampServer::StopNpcMovement(const Napi::CallbackInfo& info)
{
  try {
    const auto id = NapiHelper::ExtractUInt32(info[0], "formId");
    if (partOne->mounts.HoldsHorse(id)) return info.Env().Undefined();
    partOne->worldState.GetFormAt<MpActor>(id).StopServerMovement();
    return info.Env().Undefined();
  } catch (const std::exception& e) {
    throw Napi::Error::New(info.Env(), e.what());
  }
}

void ScampServer::EnsureNavmeshIndex()
{
  if (!navmeshParents) {
    navmeshParents.emplace();
    for (const auto& lookup : partOne->GetEspm().GetBrowser().GetDistinctRecordsByType("NAVM")) {
      if (lookup.rec->GetFlags() & 0x20) {
        continue;
      }
      // Only IDs and grid coordinates go into the index. Release the
      // unpacked bytes of each mesh before reading the next (#9718).
      espm::CompressedFieldsCache cache;
      espm::IterateFields_(lookup.rec, [&](const char* type, uint32_t size, const char* data) {
        if (std::memcmp(type, "NVNM", 4) != 0 || size < 20) {
          return;
        }
        uint32_t world = 0, cell = 0;
        std::memcpy(&world, data + 8, 4);
        std::memcpy(&cell, data + 12, 4);
        auto parent = lookup.ToGlobalId(world ? world : cell);
        const auto id = lookup.ToGlobalId(lookup.rec->GetId());
        (*navmeshParents)[parent].push_back(id);
        if (world) {
          int16_t x = 0, y = 0;
          std::memcpy(&y, data + 12, 2);
          std::memcpy(&x, data + 14, 2);
          navmeshRegions[{ parent, x, y }].push_back(id);
        }
      }, cache);
    }
  }
}

Napi::Value ScampServer::GetNavmeshRecords(const Napi::CallbackInfo& info)
{
  try {
    auto id = NapiHelper::ExtractUInt32(info[0], "cellOrWorldId");
    auto result = Napi::Array::New(info.Env());
    EnsureNavmeshIndex();
    const auto lookup = partOne->GetEspm().GetBrowser().LookupById(id);
    if (info.Length() > 1 && lookup.rec && lookup.rec->GetType() == "WRLD") {
      const auto pos = NapiHelper::ExtractNiPoint3(info[1], "pos");
      if (!std::isfinite(pos.x) || !std::isfinite(pos.y) || !std::isfinite(pos.z)) {
        throw std::invalid_argument("Navigation position must be finite");
      }
      const auto x = std::floor(pos.x / 4096), y = std::floor(pos.y / 4096);
      if (x < -32766 || x > 32765 || y < -32766 || y > 32765) {
        throw std::invalid_argument("Navigation position is outside supported cells");
      }
      size_t count = 0;
      for (int dx = -1; dx <= 1; ++dx) for (int dy = -1; dy <= 1; ++dy) {
        auto found = navmeshRegions.find({ id, int16_t(x + dx), int16_t(y + dy) });
        if (found != navmeshRegions.end()) {
          for (auto mesh : found->second) result.Set(count++, Napi::Number::New(info.Env(), mesh));
        }
      }
      return result;
    }
    auto found = navmeshParents->find(id);
    if (found != navmeshParents->end()) {
      for (size_t i = 0; i < found->second.size(); ++i) {
        result.Set(i, Napi::Number::New(info.Env(), found->second[i]));
      }
    }
    return result;
  } catch (const std::exception& e) {
    throw Napi::Error::New(info.Env(), e.what());
  }
}

/*
  THORNSWOOD (Thornswood #9536). In the game a placed activator whose base
  carries the Obstacle flag (record flag 0x02000000) cuts the navmesh under
  it while it stands shut: the game's gates, poles and portcullises, whose
  navmesh is one piece linked straight under them. The server walked its
  NPCs over that navmesh as if no gate stood there, so a warlock behind
  Harmugstahl's shut poles walked through them. This hands the gamemode
  every such placement, by place like getNavmeshRecords (a world's within
  one 4096-unit square of pos, a cell's all), with its base, position,
  rotation in radians, scale and its base's object bounds. Whether it
  stands open or shut is the gamemode's to read: this is the plugin's
  placement only. Read once over every REFR, each base's decision kept.
*/
void ScampServer::EnsureObstacleIndex()
{
  if (obstacleParents) return;
  obstacleParents.emplace();
  auto& cache = partOne->worldState.GetEspmCache();
  const auto& browser = partOne->GetEspm().GetBrowser();
  std::unordered_map<uint32_t, std::optional<espm::ObjectBounds>> bases;
  for (const auto& lookup : browser.GetDistinctRecordsByType("REFR")) {
    if (lookup.rec->GetType() != espm::REFR::kType || lookup.rec->GetFlags() & 0x20) continue;
    const auto ref = espm::Convert<espm::REFR>(lookup.rec);
    const auto data = ref->GetData(cache);
    if (!data.loc || !data.baseId) continue;
    const auto baseId = lookup.ToGlobalId(data.baseId);
    auto found = bases.find(baseId);
    if (found == bases.end()) {
      std::optional<espm::ObjectBounds> bounds;
      const auto base = browser.LookupById(baseId);
      if (base.rec && base.rec->GetType() == "ACTI" && !(base.rec->GetFlags() & 0x20) &&
          (base.rec->GetFlags() & 0x02000000)) {
        bounds = espm::GetObjectBounds(base.rec, cache);
      }
      found = bases.emplace(baseId, bounds).first;
    }
    if (!found->second) continue;
    const auto place = lookup.ToGlobalId(espm::GetWorldOrCell(browser, lookup.rec));
    if (!place) continue;
    NavmeshObstacle obstacle;
    obstacle.id = lookup.ToGlobalId(ref->GetId());
    obstacle.base = baseId;
    for (int i = 0; i < 3; ++i) {
      obstacle.pos[i] = data.loc->pos[i];
      obstacle.rot[i] = data.loc->rotRadians[i];
      obstacle.bounds[i] = found->second->pos1[i];
      obstacle.bounds[i + 3] = found->second->pos2[i];
    }
    obstacle.scale = data.scale;
    const auto parent = browser.LookupById(place);
    if (parent.rec && parent.rec->GetType() == "WRLD") {
      if (!std::isfinite(obstacle.pos[0]) || !std::isfinite(obstacle.pos[1]) ||
          std::abs(obstacle.pos[0]) > 100'000'000.f || std::abs(obstacle.pos[1]) > 100'000'000.f) continue;
      obstacleRegions[{ place, int16_t(std::floor(obstacle.pos[0] / 4096)),
                        int16_t(std::floor(obstacle.pos[1] / 4096)) }].push_back(obstacle);
    } else {
      (*obstacleParents)[place].push_back(obstacle);
    }
  }
}

Napi::Value ScampServer::GetNavmeshObstacles(const Napi::CallbackInfo& info)
{
  try {
    auto id = NapiHelper::ExtractUInt32(info[0], "cellOrWorldId");
    auto env = info.Env();
    auto result = Napi::Array::New(env);
    EnsureObstacleIndex();
    size_t count = 0;
    const auto add = [&](const NavmeshObstacle& o) {
      auto item = Napi::Object::New(env);
      item.Set("id", Napi::Number::New(env, o.id));
      item.Set("base", Napi::Number::New(env, o.base));
      auto pos = Napi::Array::New(env, 3), rot = Napi::Array::New(env, 3), bounds = Napi::Array::New(env, 6);
      for (uint32_t i = 0; i < 3; ++i) {
        pos.Set(i, Napi::Number::New(env, o.pos[i]));
        rot.Set(i, Napi::Number::New(env, o.rot[i]));
      }
      for (uint32_t i = 0; i < 6; ++i) bounds.Set(i, Napi::Number::New(env, o.bounds[i]));
      item.Set("pos", pos);
      item.Set("rot", rot);
      item.Set("scale", Napi::Number::New(env, o.scale));
      item.Set("bounds", bounds);
      result.Set(count++, item);
    };
    const auto lookup = partOne->GetEspm().GetBrowser().LookupById(id);
    if (info.Length() > 1 && lookup.rec && lookup.rec->GetType() == "WRLD") {
      const auto pos = NapiHelper::ExtractNiPoint3(info[1], "pos");
      if (!std::isfinite(pos.x) || !std::isfinite(pos.y) || !std::isfinite(pos.z)) {
        throw std::invalid_argument("Navigation position must be finite");
      }
      const auto x = std::floor(pos.x / 4096), y = std::floor(pos.y / 4096);
      if (x < -32766 || x > 32765 || y < -32766 || y > 32765) {
        throw std::invalid_argument("Navigation position is outside supported cells");
      }
      for (int dx = -1; dx <= 1; ++dx) for (int dy = -1; dy <= 1; ++dy) {
        auto found = obstacleRegions.find({ id, int16_t(x + dx), int16_t(y + dy) });
        if (found != obstacleRegions.end()) for (const auto& o : found->second) add(o);
      }
      return result;
    }
    auto found = obstacleParents->find(id);
    if (found != obstacleParents->end()) for (const auto& o : found->second) add(o);
    return result;
  } catch (const std::exception& e) {
    throw Napi::Error::New(info.Env(), e.what());
  }
}

Napi::Value ScampServer::IsObservationActive(const Napi::CallbackInfo& info)
{
  const auto actor=info[0].As<Napi::Number>().Uint32Value();
  return Napi::Boolean::New(info.Env(),partOne->IsObserving(partOne->GetUserByActor(actor)));
}

Napi::Value ScampServer::SupportsDetachedObservation(const Napi::CallbackInfo& info)
{
  return Napi::Boolean::New(info.Env(), true);
}

Napi::Value ScampServer::BeginObservation(const Napi::CallbackInfo& info)
{
  try {
    const auto owner = NapiHelper::ExtractUInt32(info[0], "ownerActor");
    const auto target = NapiHelper::ExtractUInt32(info[1], "targetActor");
    return Napi::Boolean::New(info.Env(), partOne->BeginObservation(partOne->GetUserByActor(owner), target,
      info.Length()>2&&info[2].IsBoolean()&&info[2].As<Napi::Boolean>().Value()));
  } catch (const std::exception& error) {
    throw Napi::Error::New(info.Env(), error.what());
  }
}

Napi::Value ScampServer::RenewObservation(const Napi::CallbackInfo& info)
{
  try {
    const auto owner = NapiHelper::ExtractUInt32(info[0], "ownerActor");
    const auto target = NapiHelper::ExtractUInt32(info[1], "targetActor");
    return Napi::Boolean::New(info.Env(), partOne->RenewObservation(partOne->GetUserByActor(owner), target));
  } catch (const std::exception& error) {
    throw Napi::Error::New(info.Env(), error.what());
  }
}

Napi::Value ScampServer::EndObservation(const Napi::CallbackInfo& info)
{
  try {
    const auto owner = NapiHelper::ExtractUInt32(info[0], "ownerActor");
    return Napi::Boolean::New(info.Env(), partOne->EndObservation(partOne->GetUserByActor(owner)));
  } catch (const std::exception& error) {
    throw Napi::Error::New(info.Env(), error.what());
  }
}

Napi::Value ScampServer::SupportsMountAuthority(const Napi::CallbackInfo& info)
{
  return Napi::Boolean::New(info.Env(), true);
}

Napi::Value ScampServer::SupportsHeavyArmourSwimming(const Napi::CallbackInfo& info)
{
  return Napi::Boolean::New(info.Env(), true);
}

Napi::Value ScampServer::GetActorRuntimeIdentity(const Napi::CallbackInfo& info)
{
  try {
    const auto id = NapiHelper::ExtractUInt32(info[0], "formId");
    const auto identity = partOne->worldState.GetFormAt<MpActor>(id).GetRuntimeIdentity();
    if (!identity) throw std::runtime_error("Actor runtime identity exhausted");
    return Napi::String::New(info.Env(), std::to_string(identity));
  } catch (const std::exception& error) {
    throw Napi::Error::New(info.Env(), error.what());
  }
}

Napi::Value ScampServer::GetNpcAIState(const Napi::CallbackInfo& info)
{
  try {
    const auto id = NapiHelper::ExtractUInt32(info[0], "formId");
    auto& world = partOne->worldState;
    auto& actor = world.GetFormAt<MpActor>(id);
    std::string profileKey = std::to_string(actor.GetBaseId());
    for (const auto& desc : actor.GetTemplateChain()) profileKey += ":" + desc.ToString();
    auto profile = npcAIProfiles.find(id);
    if (profile != npcAIProfiles.end() && profile->second.first != profileKey) {
      npcAIProfiles.erase(profile);
      profile = npcAIProfiles.end();
    }
    if (profile == npcAIProfiles.end()) {
      auto values = EvaluateTemplate<espm::NPC_::UseAIData>(
        &world, actor.GetBaseId(), actor.GetTemplateChain(),
        [&](const espm::LookupResult& lookup, const espm::NPC_::Data&) {
          NpcAIProfile ai;
          espm::IterateFields_(lookup.rec, [&](const char* type, uint32_t size, const char* data) {
            if (std::memcmp(type, "AIDT", 4) || size < 2) return;
            ai.aggression = static_cast<uint8_t>(data[0]);
            ai.confidence = static_cast<uint8_t>(data[1]);
            // THORNSWOOD (#6493). Byte 6 turns the aggro radius on, and the
            // three distances follow at 8, 12 and 16. The game counts a
            // Neutral person inside it as one to fight whatever the
            // aggression, which is why an Aggressive skeever attacks people
            // that none of its factions names as an enemy.
            if (size >= 20 && data[6] != 0) {
              for (size_t i = 0; i < 3; ++i)
                std::memcpy(&ai.aggroRadius[i], data + 8 + 4 * i, 4);
            }
          }, world.GetEspmCache());
          return ai;
        });
      if (values.aggression > 3 || values.confidence > 4) {
        throw std::invalid_argument("Invalid NPC aggression or confidence");
      }
      // The game skips the radius while the actor's current package lacks
      // the Aggro Radius Behavior interrupt flag (PKDT bytes 8 and 9, bit 6),
      // and checks no flag when it has no package. The server runs no
      // packages, so an NPC none of whose packages has the flag keeps the
      // radius off: a trapped wolf, an ambush, a scripted scene (#6493).
      const auto packages = EvaluateTemplate<espm::NPC_::UseAIPackages>(
        &world, actor.GetBaseId(), actor.GetTemplateChain(),
        [&](const espm::LookupResult& lookup, const espm::NPC_::Data&) {
          std::pair<size_t, size_t> counts{ 0, 0 }; // packages, with the flag
          espm::IterateFields_(lookup.rec, [&](const char* type, uint32_t size, const char* data) {
            if (std::memcmp(type, "PKID", 4) || size < 4) return;
            uint32_t localId = 0;
            std::memcpy(&localId, data, 4);
            const auto pack = partOne->GetEspm().GetBrowser().LookupById(lookup.ToGlobalId(localId));
            if (!pack.rec || pack.rec->GetType() != "PACK") return;
            ++counts.first;
            espm::IterateFields_(pack.rec, [&](const char* packType, uint32_t packSize, const char* packData) {
              if (!std::memcmp(packType, "PKDT", 4) && packSize >= 10 && (packData[8] & 0x40))
                ++counts.second;
            }, world.GetEspmCache());
          }, world.GetEspmCache());
          return counts;
        });
      if (packages.first > 0 && packages.second == 0) values.aggroRadius = { 0, 0, 0 };
      profile = npcAIProfiles.emplace(id, std::make_pair(profileKey, values)).first;
    }
    auto result = Napi::Object::New(info.Env());
    auto vector = [&](const NiPoint3& point) {
      auto array = Napi::Array::New(info.Env(), 3);
      for (size_t i = 0; i < 3; ++i) array.Set(i, point[i]);
      return array;
    };
    result.Set("profileId", actor.GetProfileId());
    result.Set("pos", vector(actor.GetPos()));
    result.Set("rot", vector(actor.GetAngle()));
    result.Set("cellOrWorld", actor.GetCellOrWorld().ToFormId(world.espmFiles));
    result.Set("isDead", actor.IsDead());
    // Thornswood #9889: one a script deleted is out of the world too, and
    // stays in memory until the gamemode destroys it.
    result.Set("isDisabled", actor.IsDisabled() || actor.IsDeleted());
    result.Set("isHuman", actor.IsCreatedAsPlayer() || actor.GetProfileId() >= 0);
    result.Set("isConnected", actor.GetUserId() != Networking::InvalidUserId);
    result.Set("isServerControlled", actor.IsServerControlled());
    result.Set("isStaggered", actor.IsServerNpcStaggered());
    // Thornswood #10534. What a spell holds it in, "" for nothing, and who
    // cast it. A freeze is said before a mood, and a mood before being held
    // where it stands (Thornswood #10588), which stops no blow of its own.
    // isRallied: it does not run.
    const auto frozen = actor.GetSpellHold(SpellHolds::Kind::Frozen);
    const auto mood = actor.GetMood();
    const auto hold = frozen ? frozen
      : mood                 ? mood
                             : actor.GetSpellHold(SpellHolds::Kind::Rooted);
    result.Set("spellHold", hold ? SpellHolds::NameOf(hold->kind) : "");
    result.Set("spellHoldFrom", hold ? hold->causerId : 0);
    result.Set("isRallied",
               actor.GetSpellHold(SpellHolds::Kind::Rally).has_value());
    const auto npcLookup =
      partOne->GetEspm().GetBrowser().LookupById(actor.GetBaseId());
    const auto npc = espm::Convert<espm::NPC_>(npcLookup.rec);
    if (!npc)
      throw std::runtime_error("NPC safety flags unavailable");
    const auto npcData = npc->GetData(world.GetEspmCache());
    const auto inherited = EvaluateTemplate<espm::NPC_::UseBaseData>(
      &world, actor.GetBaseId(), actor.GetTemplateChain(),
      [](const espm::LookupResult&, const espm::NPC_::Data& data) {
        return std::array<bool, 3>{ data.isEssential, data.isProtected,
                                   data.isUnique };
      });
    // Cleanup is conservative: either the actor's authored base or its
    // effective template may protect it. Unreadable inheritance throws.
    result.Set("isEssential", npcData.isEssential || inherited[0]);
    result.Set("isProtected", npcData.isProtected || inherited[1]);
    result.Set("isUnique", npcData.isUnique || inherited[2]);
    const auto savedLife = nlohmann::json::parse(
      actor.GetDynamicFields().GetValueDump("_skympNpcLifeGeneration"));
    if (!savedLife.is_null() && (!savedLife.is_number_integer() || savedLife < 0 ||
                               savedLife > 9007199254740991LL))
      throw std::runtime_error("Invalid persisted NPC life generation");
    const int64_t generation = savedLife.is_null() ? 0 : savedLife.get<int64_t>();
    result.Set("lifeGeneration", static_cast<double>(generation));
    const auto runtimeLife = actor.GetRuntimeLifeIdentity();
    if (!runtimeLife) throw std::runtime_error("Actor runtime identity exhausted");
    result.Set("runtimeLifeIdentity", std::to_string(runtimeLife));
    result.Set("difficultyTier", actor.GetNpcDifficultyTier());
    result.Set("aggression", profile->second.second.aggression);
    result.Set("confidence", profile->second.second.confidence);
    auto aggroRadius = Napi::Array::New(info.Env(), 3);
    for (size_t i = 0; i < 3; ++i)
      aggroRadius.Set(i, static_cast<double>(profile->second.second.aggroRadius[i]));
    result.Set("aggroRadius", aggroRadius);
    const auto raceLookup = partOne->GetEspm().GetBrowser().LookupById(actor.GetRaceId());
    const auto race = espm::Convert<espm::RACE>(raceLookup.rec);
    const auto raceFlags = race ? race->GetData(world.GetEspmCache()).flags : 0;
    const auto unarmedReach = race ? race->GetData(world.GetEspmCache()).unarmedReach : 0.f;
    const auto unarmedData = espm::GetData<espm::WEAP>(0x1f4, &world).weapDNAM;
    auto meleeReach = unarmedData && std::isfinite(unarmedData->speed) &&
      unarmedData->speed > 0 ? unarmedReach : 0.f;
    for (const auto& equipped : actor.GetEquippedWeapon()) {
      if (!equipped) continue;
      if (!actor.GetInventory().HasItem(equipped->baseId)) {meleeReach = 0; break;}
      const auto lookup = partOne->GetEspm().GetBrowser().LookupById(equipped->baseId);
      const auto weapon = espm::Convert<espm::WEAP>(lookup.rec);
      if (!weapon) continue;
      const auto data = weapon->GetData(world.GetEspmCache()).weapDNAM;
      meleeReach = data && std::isfinite(data->speed) && data->speed > 0 &&
        std::isfinite(data->reach) && data->reach > 0 ?
        (equipped->baseId == 0x1f4 ? unarmedReach :
         data->reach * espm::GetData<espm::GMST>(espm::GMST::kFCombatDistance, &world).value) : 0.f;
      break;
    }
    const auto bounds = actor.GetBounds();
    result.Set("meleeReach", std::isfinite(meleeReach) && meleeReach > 0 ? meleeReach : 0);
    result.Set("meleeAllowance", std::min(96.f, std::max(16.f,
      std::hypot(float(bounds.pos2[0]), float(bounds.pos2[1])))));
    // Thornswood #10192. How far off it can shoot what it holds, 0 for no
    // bow, no arrows for it or a race with no draw in the attack timings.
    result.Set("shotRange", ActionListener::GetServerNpcShotRange(actor));
    // An archer's other weapon (serverNpcSwapWeapon): the blade in its pack
    // while it holds the bow, and how far the bow there shoots meanwhile.
    result.Set("spareBlade", ActionListener::HasServerNpcSpareBlade(actor));
    result.Set("spareShotRange",
               ActionListener::GetServerNpcSpareShotRange(actor));
    result.Set("canSwim", (raceFlags & espm::RACE::kSwims) != 0);
    result.Set("canFly", (raceFlags & espm::RACE::kFlies) != 0);
    result.Set("immobile", (raceFlags & espm::RACE::kImmobile) != 0);
    // Thornswood #7312. What a wander and a chase or a flight move at.
    if (!actor.IsCreatedAsPlayer() && actor.GetProfileId() < 0) {
      const auto speeds = actor.GetServerMovementSpeeds();
      result.Set("walkSpeed", speeds.walk);
      result.Set("runSpeed", speeds.run);
    }
    result.Set("combatTarget", actor.GetServerCombatTarget());
    // Thornswood #10552. How long ago that blow was, whether a shield is up,
    // and how long the swing it is in still runs and still has to its first
    // blow (0 once that has landed), in milliseconds.
    result.Set("combatTargetAge",
               static_cast<double>(actor.GetServerCombatTargetAge().count()));
    result.Set("isBlocking", actor.IsBlockActive());
    const auto msUntil = [&](std::chrono::system_clock::time_point at) {
      return static_cast<double>(std::max<int64_t>(
        0,
        std::chrono::duration_cast<std::chrono::milliseconds>(
          at - world.GetTimerNow())
          .count()));
    };
    result.Set("swingEndsIn", msUntil(actor.GetServerSwingEnd()));
    result.Set("swingHitsIn", msUntil(actor.GetServerSwingFirstHit()));
    auto factions = Napi::Array::New(info.Env());
    size_t i = 0;
    for (const auto& faction : actor.GetFactions(0, 127)) {
      auto value = Napi::Object::New(info.Env());
      value.Set("id", faction.formDesc.ToFormId(world.espmFiles));
      value.Set("rank", faction.rank);
      factions.Set(i++, value);
    }
    result.Set("factions", factions);
    return result;
  } catch (const std::exception& e) {
    throw Napi::Error::New(info.Env(), e.what());
  }
}

Napi::Value ScampServer::GetFactionReactions(const Napi::CallbackInfo& info)
{
  try {
    if (!info[0].IsArray()) throw std::invalid_argument("factionIds must be an array");
    const auto input = info[0].As<Napi::Array>();
    if (input.Length() > 128) throw std::invalid_argument("At most 128 factions per request");
    auto output = Napi::Array::New(info.Env());
    size_t i = 0;
    for (uint32_t j = 0; j < input.Length(); ++j) {
      const auto id = NapiHelper::ExtractUInt32(input.Get(j), "factionId");
      for (const auto& [target, reaction] :
           partOne->worldState.GetFactionReactions(id)) {
        auto value = Napi::Object::New(info.Env());
        value.Set("source", id);
        value.Set("target", target);
        value.Set("reaction", reaction);
        output.Set(i++, value);
      }
    }
    return output;
  } catch (const std::exception& e) {
    throw Napi::Error::New(info.Env(), e.what());
  }
}

Napi::Value ScampServer::ServerNpcAttack(const Napi::CallbackInfo& info)
{
  try {
    const auto aggressor = NapiHelper::ExtractUInt32(info[0], "aggressorId");
    const auto target = NapiHelper::ExtractUInt32(info[1], "targetId");
    // Thornswood #10552. "swing" when it is left out, "power" or "bash".
    using Blow = ActionListener::ServerNpcBlow;
    auto blow = Blow::Swing;
    if (!info[2].IsUndefined()) {
      const auto name = NapiHelper::ExtractString(info[2], "blow");
      if (name == "power") {
        blow = Blow::Power;
      } else if (name == "bash") {
        blow = Blow::Bash;
      } else if (name != "swing") {
        throw std::invalid_argument("blow must be swing, power or bash");
      }
    }
    return Napi::Boolean::New(info.Env(),
      partOne->GetActionListener().ServerNpcAttack(aggressor, target, blow));
  } catch (const std::exception& e) {
    throw Napi::Error::New(info.Env(), e.what());
  }
}

// Thornswood #10552. Which blows an NPC has besides its swing, and whether
// it has a shield to raise: ActionListener::GetServerNpcMoves.
Napi::Value ScampServer::GetServerNpcMoves(const Napi::CallbackInfo& info)
{
  try {
    const auto id = NapiHelper::ExtractUInt32(info[0], "formId");
    const auto moves = partOne->GetActionListener().GetServerNpcMoves(
      partOne->worldState.GetFormAt<MpActor>(id));
    auto result = Napi::Object::New(info.Env());
    result.Set("power", moves.power);
    result.Set("bash", moves.bash);
    result.Set("shield", moves.shield);
    return result;
  } catch (const std::exception& e) {
    throw Napi::Error::New(info.Env(), e.what());
  }
}

// Thornswood #10552. Raises or lowers a server NPC's shield:
// MpActor::SetServerBlocking.
Napi::Value ScampServer::SetNpcBlocking(const Napi::CallbackInfo& info)
{
  try {
    const auto id = NapiHelper::ExtractUInt32(info[0], "formId");
    if (!info[1].IsBoolean()) {
      throw std::invalid_argument("up must be true or false");
    }
    return Napi::Boolean::New(
      info.Env(),
      partOne->worldState.GetFormAt<MpActor>(id).SetServerBlocking(
        info[1].As<Napi::Boolean>().Value()));
  } catch (const std::exception& e) {
    throw Napi::Error::New(info.Env(), e.what());
  }
}

Napi::Value ScampServer::ServerNpcShoot(const Napi::CallbackInfo& info)
{
  try {
    const auto aggressor = NapiHelper::ExtractUInt32(info[0], "aggressorId");
    const auto target = NapiHelper::ExtractUInt32(info[1], "targetId");
    return Napi::Number::New(info.Env(),
      partOne->GetActionListener().ServerNpcShoot(aggressor, target));
  } catch (const std::exception& e) {
    throw Napi::Error::New(info.Env(), e.what());
  }
}

// Thornswood #10192. ActionListener::ServerNpcSwapWeapon.
Napi::Value ScampServer::ServerNpcSwapWeapon(const Napi::CallbackInfo& info)
{
  try {
    const auto actor = NapiHelper::ExtractUInt32(info[0], "actorId");
    return Napi::Boolean::New(info.Env(),
      partOne->GetActionListener().ServerNpcSwapWeapon(actor));
  } catch (const std::exception& e) {
    throw Napi::Error::New(info.Env(), e.what());
  }
}

// Thornswood #10536. A server NPC casts: ActionListener::ServerNpcCast.
Napi::Value ScampServer::ServerNpcCast(const Napi::CallbackInfo& info)
{
  try {
    const auto caster = NapiHelper::ExtractUInt32(info[0], "casterId");
    const auto target = NapiHelper::ExtractUInt32(info[1], "targetId");
    const auto spell = NapiHelper::ExtractUInt32(info[2], "spellId");
    const auto seconds = info[3].IsUndefined()
      ? 0.f
      : NapiHelper::ExtractFloat(info[3], "seconds");
    return Napi::Number::New(info.Env(),
                             partOne->GetActionListener().ServerNpcCast(
                               caster, target, spell, seconds));
  } catch (const std::exception& e) {
    throw Napi::Error::New(info.Env(), e.what());
  }
}

// Thornswood #10536. What a server NPC can cast as it stands:
// ServerNpcSpells::Of.
Napi::Value ScampServer::GetServerNpcSpells(const Napi::CallbackInfo& info)
{
  try {
    const auto id = NapiHelper::ExtractUInt32(info[0], "formId");
    const auto spells =
      ServerNpcSpells::Of(partOne->worldState.GetFormAt<MpActor>(id));
    auto result = Napi::Array::New(info.Env(), spells.size());
    for (uint32_t i = 0; i < spells.size(); ++i) {
      auto spell = Napi::Object::New(info.Env());
      spell.Set("id", spells[i].spellId);
      spell.Set("kind", ServerNpcSpells::NameOf(spells[i].kind));
      spell.Set("range", spells[i].range);
      spell.Set("isHeld", spells[i].isHeld);
      result.Set(i, spell);
    }
    return result;
  } catch (const std::exception& e) {
    throw Napi::Error::New(info.Env(), e.what());
  }
}

// Thornswood #10536. A server NPC's frost holds whoever it hit still, when
// the gamemode says it may: SpellHolds::Land, which asks onSpellHold first.
Napi::Value ScampServer::FreezeActor(const Napi::CallbackInfo& info)
{
  try {
    const auto id = NapiHelper::ExtractUInt32(info[0], "formId");
    const auto causerId = NapiHelper::ExtractUInt32(info[1], "causerId");
    const auto seconds = NapiHelper::ExtractFloat(info[2], "seconds");
    const auto sourceId = NapiHelper::ExtractUInt32(info[3], "sourceId");
    if (!std::isfinite(seconds) || seconds <= 0.f) {
      throw std::runtime_error("seconds must be a number above 0");
    }
    return Napi::Boolean::New(
      info.Env(),
      SpellHolds::Land(partOne->worldState.GetFormAt<MpActor>(causerId),
                       partOne->worldState.GetFormAt<MpActor>(id),
                       SpellHolds::Kind::Frozen, seconds, sourceId) > 0.f);
  } catch (const std::exception& e) {
    throw Napi::Error::New(info.Env(), e.what());
  }
}

// Thornswood #10550. Whether a spell or a potion hides an actor now.
Napi::Value ScampServer::IsActorInvisible(const Napi::CallbackInfo& info)
{
  try {
    const auto id = NapiHelper::ExtractUInt32(info[0], "formId");
    return Napi::Boolean::New(
      info.Env(), partOne->worldState.GetFormAt<MpActor>(id).IsInvisible());
  } catch (const std::exception& e) {
    throw Napi::Error::New(info.Env(), e.what());
  }
}

// Thornswood #10550. Ends what a spell holds somebody in before its time,
// by the name getNpcAIState and onSpellHold give it.
Napi::Value ScampServer::EndSpellHold(const Napi::CallbackInfo& info)
{
  try {
    const auto id = NapiHelper::ExtractUInt32(info[0], "formId");
    const auto name = NapiHelper::ExtractString(info[1], "kind");
    const auto kind = SpellHolds::KindNamed(name);
    if (!kind) {
      throw std::runtime_error("No spell holds anybody as '" + name + "'");
    }
    partOne->worldState.GetFormAt<MpActor>(id).EndSpellHold(*kind);
    return info.Env().Undefined();
  } catch (const std::exception& e) {
    throw Napi::Error::New(info.Env(), e.what());
  }
}

Napi::Value ScampServer::DamageActor(const Napi::CallbackInfo& info)
{
  try {
    const auto id = NapiHelper::ExtractUInt32(info[0], "formId");
    const auto points = NapiHelper::ExtractFloat(info[1], "points");
    const auto aggressorId = NapiHelper::ExtractUInt32(info[2], "aggressorId");
    if (!std::isfinite(points) || points <= 0.f) {
      throw std::runtime_error("points must be a number above 0");
    }
    const auto find = [&](uint32_t formId) {
      auto form = partOne->worldState.LookupFormByIdNoLoad(formId);
      return form ? form->AsActor() : nullptr;
    };
    const auto actor = find(id);
    if (!actor || actor->IsDead() || actor->IsDisabled()) {
      return Napi::Boolean::New(info.Env(), false);
    }
    // Somebody who has left since gets no credit, and the wound goes on.
    actor->DamageActorValue(espm::ActorValue::Health, points,
                            find(aggressorId));
    return Napi::Boolean::New(info.Env(), true);
  } catch (const std::exception& e) {
    throw Napi::Error::New(info.Env(), e.what());
  }
}

Napi::Value ScampServer::StandStill(const Napi::CallbackInfo& info)
{
  try {
    const auto id = NapiHelper::ExtractUInt32(info[0], "formId");
    partOne->worldState.GetFormAt<MpActor>(id).StandStill();
    return info.Env().Undefined();
  } catch (const std::exception& e) {
    throw Napi::Error::New(info.Env(), e.what());
  }
}

Napi::Value ScampServer::StaggerNpc(const Napi::CallbackInfo& info)
{
  try {
    const auto id = NapiHelper::ExtractUInt32(info[0], "formId");
    auto form = partOne->worldState.LookupFormByIdNoLoad(id);
    auto actor = form ? form->AsActor() : nullptr;
    return Napi::Boolean::New(info.Env(), actor && actor->StaggerServerNpc());
  } catch (const std::exception& e) {
    throw Napi::Error::New(info.Env(), e.what());
  }
}

// Thornswood #8986. The content build's attack timing table, as JSON text,
// set whole (AttackTimings::Replace): a table it cannot read throws and
// leaves the one before in place.
Napi::Value ScampServer::SetAttackTimings(const Napi::CallbackInfo& info)
{
  try {
    const auto text = NapiHelper::ExtractString(info[0], "timingsJson");
    partOne->worldState.attackTimings.Replace(nlohmann::json::parse(text));
    return info.Env().Undefined();
  } catch (const std::exception& e) {
    throw Napi::Error::New(info.Env(), e.what());
  }
}

Napi::Value ScampServer::GetLoadedFormCount(const Napi::CallbackInfo& info)
{
  return Napi::Number::New(info.Env(), partOne->worldState.GetLoadedFormCount());
}

Napi::Value ScampServer::SetNpcPlacementExclusions(const Napi::CallbackInfo& info)
{
  try {
    if (!info[0].IsArray()) throw std::invalid_argument("NPC exclusions must be an array");
    const auto input = info[0].As<Napi::Array>();
    if (input.Length() > 20000) throw std::invalid_argument("Too many NPC exclusions");
    std::vector<uint32_t> ids;
    ids.reserve(input.Length());
    for (uint32_t i = 0; i < input.Length(); ++i)
      ids.push_back(NapiHelper::ExtractUInt32(input.Get(i), "formId"));
    partOne->worldState.SetNpcPlacementExclusions(ids);
    return info.Env().Undefined();
  } catch (const std::exception& error) {
    throw Napi::Error::New(info.Env(), error.what());
  }
}

// THORNSWOOD (Thornswood #8886). See WorldState::SetServerMadeNpcPlacements.
Napi::Value ScampServer::SetServerMadeNpcPlacements(const Napi::CallbackInfo& info)
{
  try {
    if (!info[0].IsArray()) throw std::invalid_argument("Server-made NPC placements must be an array");
    const auto input = info[0].As<Napi::Array>();
    if (input.Length() > 20000) throw std::invalid_argument("Too many server-made NPC placements");
    std::vector<uint32_t> ids;
    ids.reserve(input.Length());
    for (uint32_t i = 0; i < input.Length(); ++i)
      ids.push_back(NapiHelper::ExtractUInt32(input.Get(i), "formId"));
    partOne->worldState.SetServerMadeNpcPlacements(ids);
    return info.Env().Undefined();
  } catch (const std::exception& error) {
    throw Napi::Error::New(info.Env(), error.what());
  }
}

// THORNSWOOD (Thornswood #8994). See WorldState::PutRoomsBack.
Napi::Value ScampServer::PutRoomsBack(const Napi::CallbackInfo& info)
{
  // The gamemode keeps its rooms in lower case, and a plugin is the same
  // plugin in any case.
  const auto readDescs = [&](const Napi::Value& value, const char* what) {
    if (!value.IsArray()) {
      throw std::invalid_argument(std::string(what) +
                                  "s must be an array of descs");
    }
    const auto input = value.As<Napi::Array>();
    std::vector<uint32_t> ids;
    ids.reserve(input.Length());
    for (uint32_t i = 0; i < input.Length(); ++i) {
      const auto text = NapiHelper::ExtractString(input.Get(i), what);
      const auto desc = FormDesc::FromString(text);
      const auto formId = partOne->worldState.espmFiles.ResolveFromFile(
        desc.file, desc.shortFormId);
      if (!formId) {
        throw std::invalid_argument(text + " is in no loaded file");
      }
      ids.push_back(*formId);
    }
    return ids;
  };
  try {
    const auto rooms = readDescs(info[0], "room");
    const auto quests = info[1].IsUndefined() ? std::vector<uint32_t>()
                                              : readDescs(info[1], "quest");
    return Napi::Number::New(info.Env(),
                             partOne->worldState.PutRoomsBack(rooms, quests));
  } catch (const std::exception& error) {
    throw Napi::Error::New(info.Env(), error.what());
  }
}

// THORNSWOOD (Thornswood #7476). See KnownNames.h.
Napi::Value ScampServer::SetNamesKnownOnly(const Napi::CallbackInfo& info)
{
  try {
    partOne->knownNames.SetOnlyKnown(
      NapiHelper::ExtractBoolean(info[0], "on"));
    return info.Env().Undefined();
  } catch (const std::exception& error) {
    throw Napi::Error::New(info.Env(), error.what());
  }
}

Napi::Value ScampServer::SetKnownNames(const Napi::CallbackInfo& info)
{
  try {
    const auto listener = NapiHelper::ExtractUInt32(info[0], "listenerFormId");
    if (!info[1].IsArray()) {
      throw std::invalid_argument("Known names must be an array of form ids");
    }
    const auto input = info[1].As<Napi::Array>();
    if (input.Length() > 1000) {
      throw std::invalid_argument("Too many known names");
    }
    std::vector<uint32_t> ids;
    ids.reserve(input.Length());
    for (uint32_t i = 0; i < input.Length(); ++i) {
      ids.push_back(NapiHelper::ExtractUInt32(input.Get(i), "formId"));
    }
    partOne->knownNames.SetKnown(partOne->worldState, listener, ids);
    return info.Env().Undefined();
  } catch (const std::exception& error) {
    throw Napi::Error::New(info.Env(), error.what());
  }
}

// THORNSWOOD (Thornswood #10547). See WorldState::SetMemberRobes.
namespace {
std::vector<uint32_t> ExtractRobes(const Napi::Value& value)
{
  if (!value.IsArray()) {
    throw std::invalid_argument("Robes must be an array of form ids");
  }
  const auto input = value.As<Napi::Array>();
  std::vector<uint32_t> ids;
  ids.reserve(input.Length());
  for (uint32_t i = 0; i < input.Length(); ++i) {
    ids.push_back(NapiHelper::ExtractUInt32(input.Get(i), "formId"));
  }
  return ids;
}
}

Napi::Value ScampServer::SetMemberRobes(const Napi::CallbackInfo& info)
{
  try {
    partOne->SetMemberRobes(ExtractRobes(info[0]));
    return info.Env().Undefined();
  } catch (const std::exception& error) {
    throw Napi::Error::New(info.Env(), error.what());
  }
}

Napi::Value ScampServer::SetOwnRobes(const Napi::CallbackInfo& info)
{
  try {
    const auto actor = NapiHelper::ExtractUInt32(info[0], "actorFormId");
    partOne->SetOwnRobes(actor, ExtractRobes(info[1]));
    return info.Env().Undefined();
  } catch (const std::exception& error) {
    throw Napi::Error::New(info.Env(), error.what());
  }
}

Napi::Value ScampServer::GetLoadedNpcIds(const Napi::CallbackInfo& info)
{
  const auto ids = partOne->worldState.GetLoadedNpcIds();
  auto result = Napi::Array::New(info.Env(), ids.size());
  for (size_t i = 0; i < ids.size(); ++i) result.Set(i, ids[i]);
  return result;
}

// Thornswood #10195. Whether the world holds a form at this id, loading it
// first as get does. Until this, the only way to ask was a get that throws,
// and every "not here" was written to the log as an error.
Napi::Value ScampServer::HasForm(const Napi::CallbackInfo& info)
{
  try {
    const auto formId = NapiHelper::ExtractUInt32(info[0], "formId");
    return Napi::Boolean::New(
      info.Env(), partOne->worldState.LookupFormById(formId) != nullptr);
  } catch (std::exception& e) {
    throw Napi::Error::New(info.Env(), std::string(e.what()));
  }
}

Napi::Value ScampServer::GetAllForms(const Napi::CallbackInfo& info)
{
  try {
    uint32_t modIndex = NapiHelper::ExtractUInt32(info[0], "modIndex");

    std::shared_ptr<std::vector<uint32_t>> forms =
      partOne->worldState.GetAllForms(modIndex);

    if (!forms) {
      static const auto kEmptyVector =
        std::make_shared<std::vector<uint32_t>>();
      forms = kEmptyVector;
    }

    size_t bufferSizeBytes = forms->size() * sizeof(uint32_t);
    void* data = const_cast<uint32_t*>(forms->data());

    Napi::ArrayBuffer arrayBuffer = Napi::ArrayBuffer::New(
      info.Env(), data, bufferSizeBytes,
      [forms](Napi::Env /*env*/, void* /*externalData*/) mutable {
        forms.reset();
      });

    size_t elementCount = forms->size();
    Napi::TypedArray typedArray =
      Napi::Uint32Array::New(info.Env(), elementCount, arrayBuffer, 0);

    return typedArray;

  } catch (std::exception& e) {
    throw Napi::Error::New(info.Env(), std::string(e.what()));
  }
}

Napi::Value ScampServer::GetEspmLoadOrder(const Napi::CallbackInfo& info)
{
  try {
    auto fileNames = partOne->GetEspm().GetFileNames();
    auto arr = Napi::Array::New(info.Env(), fileNames.size());
    for (int i = 0; i < static_cast<int>(fileNames.size()); ++i) {
      arr.Set(i, Napi::String::New(info.Env(), fileNames[i]));
    }
    return arr;
  } catch (std::exception& e) {
    throw Napi::Error::New(info.Env(), std::string(e.what()));
  }
}

Napi::Value ScampServer::GetDescFromId(const Napi::CallbackInfo& info)
{
  try {
    auto formId = NapiHelper::ExtractUInt32(info[0], "formId");
    auto formDesc =
      FormDesc::FromFormId(formId, partOne->GetEspm().GetLoadOrder());

    return Napi::String::New(info.Env(), formDesc.ToString());
  } catch (std::exception& e) {
    throw Napi::Error::New(info.Env(), std::string(e.what()));
  }
}

Napi::Value ScampServer::GetIdFromDesc(const Napi::CallbackInfo& info)
{
  try {
    auto formDescStr = NapiHelper::ExtractString(info[0], "formDesc");
    auto formDesc = FormDesc::FromString(formDescStr);

    return Napi::Number::New(
      info.Env(), formDesc.ToFormId(partOne->GetEspm().GetLoadOrder()));
  } catch (std::exception& e) {
    throw Napi::Error::New(info.Env(), std::string(e.what()));
  }
}

const std::shared_ptr<const StableIds>& ScampServer::GetStableIds()
{
  if (!stableIds) {
    stableIds = DatabaseFactory::MakeStableIds(
      serverSettings, logger, partOne->GetEspm().GetLoadOrder());
  }
  return stableIds;
}

namespace {
// What one call to encodeInventory or decodeInventory said: the notes say
// what was kept as a number or dropped, so they go in the log the way the
// save driver's do.
void LogInventoryNotes(const std::shared_ptr<spdlog::logger>& logger,
                       const char* call, const StableIds::Notes& notes)
{
  for (const auto& note : notes) {
    logger->warn("{}: {}", call, note);
  }
}

// The inventory argument, as the document StableIds reads: an object with
// an entries array, the shape mp.get(actor, 'inventory') gives.
nlohmann::json InventoryArgument(const Napi::CallbackInfo& info)
{
  if (info.Length() < 1 || !info[0].IsObject()) {
    throw std::runtime_error(
      "Expected an inventory ({ entries: [...] }) as the first argument");
  }
  auto inventory =
    nlohmann::json::parse(NapiHelper::Stringify(info.Env(), info[0]));
  if (!inventory.is_object() || !inventory["entries"].is_array()) {
    throw std::runtime_error(
      "Expected an inventory ({ entries: [...] }) as the first argument");
  }
  return inventory;
}

std::string WhereArgument(const Napi::CallbackInfo& info)
{
  if (info.Length() >= 2 && info[1].IsString()) {
    return info[1].As<Napi::String>().Utf8Value();
  }
  return "inventory";
}
}

// Thornswood #6245: the gamemode keeps whole pack entries in its own saves
// (a merchant's stock, a stall's goods, a cart's load). encodeInventory
// returns a copy of the inventory with every id a plugin owns written by
// plugin, and a made bottle's or made enchantment's id as "made", the way a
// change form keeps them (database_drivers/utils/StableIds.h).
Napi::Value ScampServer::EncodeInventory(const Napi::CallbackInfo& info)
{
  try {
    auto inventory = InventoryArgument(info);
    StableIds::Notes notes;
    GetStableIds()->EncodeInventory(inventory, WhereArgument(info), notes);
    LogInventoryNotes(logger, "encodeInventory", notes);
    return NapiHelper::ParseJson(info.Env(), inventory);
  } catch (std::exception& e) {
    throw Napi::Error::New(info.Env(), std::string(e.what()));
  }
}

// The way back, in this load order: plain numbers stay as they are (an
// inventory saved before this), an entry from a forgotten plugin is dropped
// and said in the log, and a plugin that is neither loaded nor forgotten
// throws, naming the second argument (what is being read).
Napi::Value ScampServer::DecodeInventory(const Napi::CallbackInfo& info)
{
  try {
    auto inventory = InventoryArgument(info);
    StableIds::Notes notes;
    GetStableIds()->DecodeInventory(inventory, WhereArgument(info), notes);
    LogInventoryNotes(logger, "decodeInventory", notes);
    return NapiHelper::ParseJson(info.Env(), inventory);
  } catch (std::exception& e) {
    throw Napi::Error::New(info.Env(), std::string(e.what()));
  }
}

namespace {
VarValue CallPapyrusFunctionImpl(const std::shared_ptr<PartOne>& partOne,
                                 CallType callType,
                                 const std::string& className,
                                 const std::string& functionName,
                                 const VarValue& self,
                                 std::vector<VarValue>& args)
{
  bool treatNumberAsInt = false; // TODO?

  VarValue res;

  auto& vm = partOne->worldState.GetPapyrusVm();
  if (callType == CallType::Method) {
    if (self.GetType() == VarValue::Type::kType_Object) {
      res = vm.CallMethod(static_cast<IGameObject*>(self), functionName.data(),
                          args);
    } else {
      throw std::runtime_error(
        "Can't call Papyrus method on non-object self '" + self.ToString() +
        "'");
    }
  } else if (callType == CallType::Global) {
    res = vm.CallStatic(className, functionName, args);
  } else {
    throw std::runtime_error(
      "Unknown call type, expected one of ['method', 'global']");
  }

  return res;
}
}

Napi::Value ScampServer::CallPapyrusFunction(const Napi::CallbackInfo& info)
{
  // This function throws exceptions in case of bad input
  // But it also catches exceptions from the Papyrus VM functions
  // This is because
  // 1) they're rare and unexpected, and we don't want to crash the sever
  // 2) in Papyrus (not JS) we catch them all. so it's consistent
  // 3) we plan replacing all exceptions with logs in Papyrus VM functions
  try {
    auto callType = NapiHelper::ExtractString(info[0], "callType");
    auto className = NapiHelper::ExtractString(info[1], "className");
    auto functionName = NapiHelper::ExtractString(info[2], "functionName");
    auto self = PapyrusUtils::GetPapyrusValueFromJsValue(info[3], false,
                                                         partOne->worldState);

    auto arr = NapiHelper::ExtractArray(info[4], "args");
    auto arrSize = arr.Length();

    bool treatNumberAsInt = false; // TODO?

    std::vector<VarValue> args;
    args.resize(arrSize);
    for (int i = 0; i < arrSize; ++i) {
      args[i] = PapyrusUtils::GetPapyrusValueFromJsValue(
        arr.Get(i), treatNumberAsInt, partOne->worldState);
    }

    CallType callTypeEnum;

    if (callType == "method") {
      callTypeEnum = CallType::Method;
    } else if (callType == "global") {
      callTypeEnum = CallType::Global;
    } else {
      throw std::runtime_error("Unknown call type '" + callType +
                               "', expected one of ['method', 'global']");
    }

    auto res = CallPapyrusFunctionImpl(partOne, callTypeEnum, className,
                                       functionName, self, args);

    return PapyrusUtils::GetJsValueFromPapyrusValue(
      info.Env(), res, partOne->worldState.espmFiles);
  } catch (std::exception& e) {
    throw Napi::Error::New(info.Env(), std::string(e.what()));
  }
}

Napi::Value ScampServer::RegisterPapyrusFunction(
  const Napi::CallbackInfo& info)
{
  try {
    auto callType = NapiHelper::ExtractString(info[0], "callType");
    auto className = NapiHelper::ExtractString(info[1], "className");
    auto functionName = NapiHelper::ExtractString(info[2], "functionName");
    auto f = NapiHelper::ExtractFunction(info[3], "f");

    std::shared_ptr<Napi::Reference<Napi::Function>> functionRef(
      new Napi::Reference<Napi::Function>(
        Napi::Persistent<Napi::Function>(f)));

    auto& vm = partOne->worldState.GetPapyrusVm();

    auto* wst = &partOne->worldState;

    FunctionType fType;

    if (callType == "method") {
      fType = FunctionType::Method;
    } else if (callType == "global") {
      fType = FunctionType::GlobalFunction;
    } else {
      throw std::runtime_error("Unknown callType " + callType);
    }

    vm.RegisterFunction(
      className, functionName, fType,
      [functionRef, wst, env = info.Env()](const VarValue& self,
                                           const std::vector<VarValue>& args) {
        Napi::Value jsSelf =
          PapyrusUtils::GetJsValueFromPapyrusValue(env, self, wst->espmFiles);

        auto jsArgs = Napi::Array::New(env, args.size());
        for (int i = 0; i < static_cast<int>(args.size()); ++i) {
          jsArgs.Set(i,
                     PapyrusUtils::GetJsValueFromPapyrusValue(env, args[i],
                                                              wst->espmFiles));
        }

        auto jsResult = functionRef->Value().Call({ jsSelf, jsArgs });

        bool treatResultAsInt = false; // TODO?

        return PapyrusUtils::GetPapyrusValueFromJsValue(
          jsResult, treatResultAsInt, *wst);
      });

    return info.Env().Undefined();
  } catch (std::exception& e) {
    throw Napi::Error::New(info.Env(), std::string(e.what()));
  }
}

Napi::Value ScampServer::SetPacketHistoryRecording(
  const Napi::CallbackInfo& info)
{
  try {
    auto userId = NapiHelper::ExtractUInt32(info[0], "userId");
    bool isRecording = NapiHelper::ExtractBoolean(info[1], "isRecording");
    partOne->SetPacketHistoryRecording(userId, isRecording);
    return info.Env().Undefined();
  } catch (std::exception& e) {
    throw Napi::Error::New(info.Env(), std::string(e.what()));
  }
}

Napi::Value ScampServer::GetPacketHistory(const Napi::CallbackInfo& info)
{
  try {
    auto userId = NapiHelper::ExtractUInt32(info[0], "userId");
    auto history = partOne->GetPacketHistory(userId);
    return PacketHistoryWrapper::ToNapiValue(history, info.Env());
  } catch (std::exception& e) {
    throw Napi::Error::New(info.Env(), std::string(e.what()));
  }
}

Napi::Value ScampServer::ClearPacketHistory(const Napi::CallbackInfo& info)
{
  try {
    auto userId = NapiHelper::ExtractUInt32(info[0], "userId");
    partOne->ClearPacketHistory(userId);
    return info.Env().Undefined();
  } catch (std::exception& e) {
    throw Napi::Error::New(info.Env(), std::string(e.what()));
  }
}

Napi::Value ScampServer::RequestPacketHistoryPlayback(
  const Napi::CallbackInfo& info)
{
  try {
    auto userId = NapiHelper::ExtractUInt32(info[0], "userId");
    auto packetHistory = NapiHelper::ExtractObject(info[1], "packetHistory");

    PacketHistory history = PacketHistoryWrapper::FromNapiValue(packetHistory);

    partOne->RequestPacketHistoryPlayback(userId, history);
    return info.Env().Undefined();
  } catch (std::exception& e) {
    throw Napi::Error::New(info.Env(), std::string(e.what()));
  }
}

Napi::Value ScampServer::FindFormsByPropertyValue(
  const Napi::CallbackInfo& info)
{
  try {
    auto propertyName = NapiHelper::ExtractString(info[0], "propertyName");
    auto propertyValue = info[1];

    if (!propertyName.starts_with(
          MpObjectReference::GetPropertyPrefixPrivateIndexed())) {
      spdlog::error("FindFormsByPropertyValue - Attempt to search for "
                    "non-indexed property '{}'",
                    propertyName);
    }

    auto propertyValueStringified =
      NapiHelper::Stringify(info.Env(), propertyValue);

    if (propertyName == "private.indexed.cellDesignObjectUuid") {
      const auto ids = partOne->worldState.FindCellDesignObjects(propertyValueStringified);
      auto result = Napi::Array::New(info.Env(), ids.size());
      for (size_t i = 0; i < ids.size(); ++i) {
        result.Set(static_cast<uint32_t>(i), Napi::Number::New(info.Env(), ids[i]));
      }
      return result;
    }

    auto mapKey = partOne->worldState.MakePrivateIndexedPropertyMapKey(
      propertyName, propertyValueStringified);

    auto& formIds =
      partOne->worldState.GetActorsByPrivateIndexedProperty(mapKey);
    auto result = Napi::Array::New(info.Env(), formIds.size());
    uint32_t i = 0;
    for (auto formId : formIds) {
      result.Set(i, Napi::Number::New(info.Env(), formId));
      ++i;
    }
    return result;
  } catch (std::exception& e) {
    throw Napi::Error::New(info.Env(), std::string(e.what()));
  }
}

Napi::Value ScampServer::GetPrometheusMetrics(const Napi::CallbackInfo& info)
{
  try {
    return Napi::String::New(info.Env(), promRegistry->serialize());
  } catch (std::exception& e) {
    throw Napi::Error::New(info.Env(), std::string(e.what()));
  }
}

Napi::Value ScampServer::SP3ListClasses(const Napi::CallbackInfo& info)
{
  try {
    auto classNames = partOne->worldState.GetPapyrusVm().ListClasses();

    auto result = Napi::Array::New(info.Env(), 0);

    for (auto& className : classNames) {
      result.Set(result.Length(),
                 Napi::String::New(info.Env(), className.data()));
    }

    return result;
  } catch (std::exception& e) {
    throw Napi::Error::New(info.Env(), std::string(e.what()));
  }
}

Napi::Value ScampServer::SP3GetBaseClass(const Napi::CallbackInfo& info)
{
  try {
    auto className = NapiHelper::ExtractString(info[0], "className");
    CIString baseClass =
      partOne->worldState.GetPapyrusVm().GetBaseClass(className.data());
    return Napi::String::New(info.Env(), baseClass.data());
  } catch (std::exception& e) {
    throw Napi::Error::New(info.Env(), std::string(e.what()));
  }
}

Napi::Value ScampServer::SP3ListStaticFunctions(const Napi::CallbackInfo& info)
{
  try {
    auto className = NapiHelper::ExtractString(info[0], "className");
    auto staticFunctions =
      partOne->worldState.GetPapyrusVm().ListStaticFunctions(className.data());
    auto result = Napi::Array::New(info.Env(), staticFunctions.size());
    size_t i = 0;
    for (auto& staticFunction : staticFunctions) {
      result.Set(i, Napi::String::New(info.Env(), staticFunction.data()));
      ++i;
    }
    return result;
  } catch (std::exception& e) {
    throw Napi::Error::New(info.Env(), std::string(e.what()));
  }
}

Napi::Value ScampServer::SP3ListMethods(const Napi::CallbackInfo& info)
{
  try {
    auto className = NapiHelper::ExtractString(info[0], "className");
    auto methods =
      partOne->worldState.GetPapyrusVm().ListMethods(className.data());
    auto result = Napi::Array::New(info.Env(), methods.size());
    size_t i = 0;
    for (auto& method : methods) {
      result.Set(i, Napi::String::New(info.Env(), method.data()));
      ++i;
    }
    return result;
  } catch (std::exception& e) {
    throw Napi::Error::New(info.Env(), std::string(e.what()));
  }
}

Napi::Value ScampServer::SP3GetFunctionImplementation(
  const Napi::CallbackInfo& info)
{
  try {
    auto className = NapiHelper::ExtractString(info[1], "className");
    auto functionName = NapiHelper::ExtractString(info[2], "functionName");

    NativeFunction functionImplementationStatic, functionImplementationMethod;

    constexpr bool kIsStaticTrue = true;
    functionImplementationStatic =
      partOne->worldState.GetPapyrusVm().GetFunctionImplementation(
        className.data(), functionName.data(), kIsStaticTrue);

    constexpr bool kIsStaticFalse = false;
    functionImplementationMethod =
      partOne->worldState.GetPapyrusVm().GetFunctionImplementation(
        className.data(), functionName.data(), kIsStaticFalse);

    if (!functionImplementationStatic && !functionImplementationMethod) {
      return info.Env().Undefined();
    }

    auto function = [className, functionName, functionImplementationStatic,
                     functionImplementationMethod,
                     this](const Napi::CallbackInfo& info) -> Napi::Value {
      try {
        Napi::Value jsThis = info.This();

        // Hack to detect that this arg refers to class not to an object, so
        // it's a static call
        if (jsThis.IsObject()) {
          if (jsThis.As<Napi::Object>().Get("desc").IsUndefined()) {
            jsThis = info.Env().Undefined();
          }
        }

        std::vector<VarValue> args;

        for (size_t i = 0; i < info.Length(); ++i) {
          auto arg = PapyrusUtils::GetPapyrusValueFromJsValue(
            info[i], false, partOne->worldState);
          args.push_back(arg);
        }

        VarValue self = jsThis.IsUndefined()
          ? VarValue::None()
          : PapyrusUtils::GetPapyrusValueFromJsValue(jsThis, false,
                                                     partOne->worldState);

        CallType callType =
          jsThis.IsUndefined() ? CallType::Global : CallType::Method;

        VarValue res = CallPapyrusFunctionImpl(partOne, callType, className,
                                               functionName, self, args);

        auto jsRes = PapyrusUtils::GetJsValueFromPapyrusValue(
          info.Env(), res, partOne->worldState.espmFiles);

        if (jsRes.IsObject()) {

          PexScript::Lazy pexScriptLazy =
            partOne->worldState.GetPapyrusVm().GetPexByName(className.data());

          if (pexScriptLazy.fn) {
            std::shared_ptr<PexScript> pexScript = pexScriptLazy.fn();

            if (pexScript) {
              auto& obj = pexScript->objectTable.at(0);
              auto& states = obj.states;
              auto& autoStateName = obj.autoStateName;
              auto stateIt = std::find_if(states.begin(), states.end(),
                                          [&](const auto& state) {
                                            return state.name == autoStateName;
                                          });
              if (stateIt != states.end()) {
                auto& state = *stateIt;
                auto& functions = state.functions;
                auto functionIt = std::find_if(
                  functions.begin(), functions.end(),
                  [&](const auto& function) {
                    return Utils::stricmp(function.name.data(),
                                          functionName.data()) == 0;
                  });
                if (functionIt != functions.end()) {
                  auto& function = functionIt->function;
                  jsRes.As<Napi::Object>().Set("_sp3ObjectType",
                                               function.returnType);
                }
              }
            }
          }
        }

        return jsRes;
      } catch (std::exception& e) {
        throw Napi::Error::New(info.Env(), std::string(e.what()));
      }
    };

    return Napi::Function::New(info.Env(), function);
  } catch (std::exception& e) {
    throw Napi::Error::New(info.Env(), std::string(e.what()));
  }
}

Napi::Value ScampServer::SP3DynamicCast(const Napi::CallbackInfo& info)
{
  try {
    auto object = PapyrusUtils::GetPapyrusValueFromJsValue(
      info[0], false, partOne->worldState);
    auto className = NapiHelper::ExtractString(info[1], "className");

    bool result =
      partOne->worldState.GetPapyrusVm().DynamicCast(object, className.data());

    return Napi::Boolean::New(info.Env(), result);
  } catch (std::exception& e) {
    throw Napi::Error::New(info.Env(), std::string(e.what()));
  }
}

bool ScampServer::IsGameModeInsideDeathEventHandler(
  uint32_t dyingFormId, float* outHealthPercentageBeforeDeath,
  float* outMagickaPercentageBeforeDeath,
  float* outStaminaPercentageBeforeDeath) const
{
  auto& stack = partOne->worldState.currentGameModeEventsStack;
  auto it = std::find_if(
    stack.begin(), stack.end(), [dyingFormId](GameModeEvent* event) {
      auto deathEvent = dynamic_cast<DeathEvent*>(event);
      return deathEvent && deathEvent->GetDyingActorId() == dyingFormId;
    });

  if (it == stack.end()) {
    return false;
  }

  auto deathEvent = dynamic_cast<DeathEvent*>(*it);

  if (outHealthPercentageBeforeDeath) {
    *outHealthPercentageBeforeDeath =
      deathEvent->GetHealthPercentageBeforeDeath();
  }

  if (outMagickaPercentageBeforeDeath) {
    *outMagickaPercentageBeforeDeath =
      deathEvent->GetMagickaPercentageBeforeDeath();
  }

  if (outStaminaPercentageBeforeDeath) {
    *outStaminaPercentageBeforeDeath =
      deathEvent->GetStaminaPercentageBeforeDeath();
  }

  return true;
}
