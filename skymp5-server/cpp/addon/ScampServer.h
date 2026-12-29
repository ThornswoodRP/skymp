#pragma once

#include "GamemodeApi.h"
#include "LocalizationProvider.h"
#include "NetworkingMock.h"
#include "PartOne.h"
#include "ScampServerListener.h"

#include <map>
#include <memory>
#include <optional>

#include <napi.h>
#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

namespace prometheus {
class Registry;
}

class StableIds;

class ScampServer : public Napi::ObjectWrap<ScampServer>
{
  friend class ScampServerListener;

public:
  static Napi::Object Init(Napi::Env env, Napi::Object exports);
  ScampServer(const Napi::CallbackInfo& info);

  static Napi::Value WriteLogs(const Napi::CallbackInfo& info);
  // writeFileWhole as the addon's own export, for files written before a
  // ScampServer exists (the manifest, Thornswood #4624).
  static Napi::Value WriteFileWholeExport(const Napi::CallbackInfo& info);

  // private methods, not intended for use in gamemode
  Napi::Value _SetSelf(const Napi::CallbackInfo& info);

  // public API methods
  Napi::Value AttachSaveStorage(const Napi::CallbackInfo& info);
  Napi::Value CompleteSavesForShutdown(const Napi::CallbackInfo& info);
  Napi::Value WritePrivateEconomyLedger(const Napi::CallbackInfo& info);
  Napi::Value WriteFileWhole(const Napi::CallbackInfo& info);
  Napi::Value Tick(const Napi::CallbackInfo& info);
  Napi::Value GetRealmClock(const Napi::CallbackInfo& info);
  Napi::Value SetRealmClock(const Napi::CallbackInfo& info);
  Napi::Value On(const Napi::CallbackInfo& info);
  Napi::Value CreateActor(const Napi::CallbackInfo& info);
  Napi::Value SetUserActor(const Napi::CallbackInfo& info);
  Napi::Value GetUserActor(const Napi::CallbackInfo& info);
  Napi::Value GetUserGuid(const Napi::CallbackInfo& info);
  Napi::Value IsConnected(const Napi::CallbackInfo& info);
  Napi::Value GetActorPos(const Napi::CallbackInfo& info);
  Napi::Value GetActorCellOrWorld(const Napi::CallbackInfo& info);
  Napi::Value GetActorName(const Napi::CallbackInfo& info);
  Napi::Value DestroyActor(const Napi::CallbackInfo& info);
  Napi::Value SetRaceMenuOpen(const Napi::CallbackInfo& info);
  Napi::Value GetActorsByProfileId(const Napi::CallbackInfo& info);
  Napi::Value GetUnreadableChangeForms(const Napi::CallbackInfo& info);
  Napi::Value SetEnabled(const Napi::CallbackInfo& info);
  Napi::Value CreateBot(const Napi::CallbackInfo& info);
  Napi::Value GetUserByActor(const Napi::CallbackInfo& info);
  Napi::Value GetUserIp(const Napi::CallbackInfo& info);
  Napi::Value GetConnectionStats(const Napi::CallbackInfo& info);
  Napi::Value Kick(const Napi::CallbackInfo& info);

  Napi::Value GetLocalizedString(const Napi::CallbackInfo& info);
  Napi::Value GetServerSettings(const Napi::CallbackInfo& info);
  Napi::Value Clear(const Napi::CallbackInfo& info);
  Napi::Value MakeProperty(const Napi::CallbackInfo& info);
  Napi::Value MakeEventSource(const Napi::CallbackInfo& info);
  Napi::Value Get(const Napi::CallbackInfo& info);
  Napi::Value Set(const Napi::CallbackInfo& info);
  Napi::Value ValidateInventoryTransaction(const Napi::CallbackInfo& info);
  Napi::Value ValidateInventoryAdmission(const Napi::CallbackInfo& info);
  Napi::Value CompareAndSetInventory(const Napi::CallbackInfo& info);
  Napi::Value SetInventoriesTogether(const Napi::CallbackInfo& info);
  Napi::Value CompareAndSetInventoryAndProperty(const Napi::CallbackInfo& info);
  Napi::Value CompareAndSetActorProperty(const Napi::CallbackInfo& info);
  Napi::Value CompareAndSetActorPropertyAndSpells(const Napi::CallbackInfo& info);
  Napi::Value CompareAndSetActorInventoryAndEquipment(const Napi::CallbackInfo& info);
  Napi::Value GetActorLearnedSpells(const Napi::CallbackInfo& info);
  Napi::Value CompareAndSetInventoryImpl(const Napi::CallbackInfo& info,
                                         bool withProperty);
  Napi::Value GetInventoryReceipt(const Napi::CallbackInfo& info);
  Napi::Value GetSavedInventoryReceipt(const Napi::CallbackInfo& info);
  Napi::Value Place(const Napi::CallbackInfo& info);
  Napi::Value PlaceDisabledFurniture(const Napi::CallbackInfo& info);
  Napi::Value PlaceFerryDeck(const Napi::CallbackInfo& info);
  Napi::Value CanPlaceFerryDeck(const Napi::CallbackInfo& info);
  Napi::Value MoveFerryDeck(const Napi::CallbackInfo& info);
  Napi::Value CarryFerryPassengers(const Napi::CallbackInfo& info);
  Napi::Value RetireFerryDeck(const Napi::CallbackInfo& info);
  Napi::Value CleanupFerryDecks(const Napi::CallbackInfo& info);
  Napi::Value ProjectFerryPassenger(const Napi::CallbackInfo& info);
  Napi::Value LookupEspmRecordById(const Napi::CallbackInfo& info);
  Napi::Value GetNeighborsByPosition(const Napi::CallbackInfo& info);
  Napi::Value GetAllForms(const Napi::CallbackInfo& info);
  Napi::Value LoadNpcBatch(const Napi::CallbackInfo& info);
  Napi::Value PrepareNpcLoad(const Napi::CallbackInfo& info);
  Napi::Value SetNpcServerControlled(const Napi::CallbackInfo& info);
  Napi::Value SetNpcDifficultyTier(const Napi::CallbackInfo& info);
  // THORNSWOOD: the Server Mechanics package's natives (MechanicsApi.cpp,
  // CraftingEditorApi.cpp).
  Napi::Value GetCombatRuleOverrides(const Napi::CallbackInfo& info);
  Napi::Value SetCombatRuleOverrides(const Napi::CallbackInfo& info);
  Napi::Value SupportsPlayerBaseMovement(const Napi::CallbackInfo& info);
  Napi::Value GetPlayerBaseCatalog(const Napi::CallbackInfo& info);
  Napi::Value SetPlayerBaseOverrides(const Napi::CallbackInfo& info);
  Napi::Value GetPlayerBaseValues(const Napi::CallbackInfo& info);
  Napi::Value GetSpellDamageCatalog(const Napi::CallbackInfo& info);
  Napi::Value SetSpellDamageOverrides(const Napi::CallbackInfo& info);
  Napi::Value GetEquipmentBaseCatalog(const Napi::CallbackInfo& info);
  Napi::Value SetEquipmentBaseOverrides(const Napi::CallbackInfo& info);
  Napi::Value GetCraftingEditorCatalog(const Napi::CallbackInfo& info);
  Napi::Value SetCraftingEditorOverrides(const Napi::CallbackInfo& info);
  Napi::Value ConfigureDungeonReward(const Napi::CallbackInfo& info);
  Napi::Value SetNpcCombatStats(const Napi::CallbackInfo& info);
  Napi::Value SetRisen(const Napi::CallbackInfo& info);
  Napi::Value GetPersistenceCapabilities(const Napi::CallbackInfo& info);
  Napi::Value BeginPersistenceFence(const Napi::CallbackInfo& info);
  Napi::Value PollPersistenceFence(const Napi::CallbackInfo& info);
  Napi::Value CancelPersistenceFence(const Napi::CallbackInfo& info);
  Napi::Value UpdateNpcMovement(const Napi::CallbackInfo& info);
  Napi::Value StopNpcMovement(const Napi::CallbackInfo& info);
  Napi::Value GetNavmeshRecords(const Napi::CallbackInfo& info);
  Napi::Value GetNavmeshObstacles(const Napi::CallbackInfo& info);
  Napi::Value GetNpcAIState(const Napi::CallbackInfo& info);
  Napi::Value GetActorRuntimeIdentity(const Napi::CallbackInfo& info);
  Napi::Value IsObservationActive(const Napi::CallbackInfo& info);
  Napi::Value SupportsDetachedObservation(const Napi::CallbackInfo& info);
  Napi::Value BeginObservation(const Napi::CallbackInfo& info);
  Napi::Value RenewObservation(const Napi::CallbackInfo& info);
  Napi::Value EndObservation(const Napi::CallbackInfo& info);
  Napi::Value SupportsMountAuthority(const Napi::CallbackInfo& info);
  Napi::Value SupportsHeavyArmourSwimming(const Napi::CallbackInfo& info);
  Napi::Value GetFactionReactions(const Napi::CallbackInfo& info);
  Napi::Value ServerNpcAttack(const Napi::CallbackInfo& info);
  Napi::Value ServerNpcShoot(const Napi::CallbackInfo& info);
  Napi::Value ServerNpcSwapWeapon(const Napi::CallbackInfo& info);
  Napi::Value ServerNpcCast(const Napi::CallbackInfo& info);
  Napi::Value GetServerNpcSpells(const Napi::CallbackInfo& info);
  Napi::Value FreezeActor(const Napi::CallbackInfo& info);
  Napi::Value IsActorInvisible(const Napi::CallbackInfo& info);
  Napi::Value EndSpellHold(const Napi::CallbackInfo& info);
  Napi::Value GetServerNpcMoves(const Napi::CallbackInfo& info);
  Napi::Value SetNpcBlocking(const Napi::CallbackInfo& info);
  Napi::Value StaggerNpc(const Napi::CallbackInfo& info);
  Napi::Value DamageActor(const Napi::CallbackInfo& info);
  Napi::Value StandStill(const Napi::CallbackInfo& info);
  Napi::Value SetAttackTimings(const Napi::CallbackInfo& info);
  Napi::Value SheatheNpcWeapon(const Napi::CallbackInfo& info);
  Napi::Value PlayNpcIdle(const Napi::CallbackInfo& info);
  Napi::Value GetLoadedFormCount(const Napi::CallbackInfo& info);
  Napi::Value SetNpcPlacementExclusions(const Napi::CallbackInfo& info);
  Napi::Value SetServerMadeNpcPlacements(const Napi::CallbackInfo& info);
  Napi::Value SetNamesKnownOnly(const Napi::CallbackInfo& info);
  Napi::Value PutRoomsBack(const Napi::CallbackInfo& info);
  Napi::Value SetKnownNames(const Napi::CallbackInfo& info);
  Napi::Value SetMemberRobes(const Napi::CallbackInfo& info);
  Napi::Value SetOwnRobes(const Napi::CallbackInfo& info);
  Napi::Value GetLoadedNpcIds(const Napi::CallbackInfo& info);
  Napi::Value HasForm(const Napi::CallbackInfo& info);
  Napi::Value GetEspmLoadOrder(const Napi::CallbackInfo& info);
  Napi::Value GetDescFromId(const Napi::CallbackInfo& info);
  Napi::Value GetIdFromDesc(const Napi::CallbackInfo& info);
  Napi::Value EncodeInventory(const Napi::CallbackInfo& info);
  Napi::Value DecodeInventory(const Napi::CallbackInfo& info);
  Napi::Value CallPapyrusFunction(const Napi::CallbackInfo& info);
  Napi::Value RegisterPapyrusFunction(const Napi::CallbackInfo& info);
  Napi::Value SendCustomPacket(const Napi::CallbackInfo& info);

  Napi::Value SetPacketHistoryRecording(const Napi::CallbackInfo& info);
  Napi::Value GetPacketHistory(const Napi::CallbackInfo& info);
  Napi::Value ClearPacketHistory(const Napi::CallbackInfo& info);
  Napi::Value RequestPacketHistoryPlayback(const Napi::CallbackInfo& info);

  Napi::Value GetPrometheusMetrics(const Napi::CallbackInfo& info);

  Napi::Value FindFormsByPropertyValue(const Napi::CallbackInfo& info);

  // SkyrimPlatform3 backend implementation

  Napi::Value SP3ListClasses(const Napi::CallbackInfo& info);
  Napi::Value SP3GetBaseClass(const Napi::CallbackInfo& info);
  Napi::Value SP3ListStaticFunctions(const Napi::CallbackInfo& info);
  Napi::Value SP3ListMethods(const Napi::CallbackInfo& info);
  Napi::Value SP3GetFunctionImplementation(const Napi::CallbackInfo& info);
  Napi::Value SP3DynamicCast(const Napi::CallbackInfo& info);

  const std::shared_ptr<PartOne>& GetPartOne() const { return partOne; }
  const GamemodeApi::State& GetGamemodeApiState() const
  {
    return gamemodeApiState;
  }

  bool IsGameModeInsideDeathEventHandler(
    uint32_t dyingFormId, float* outHealthPercentageBeforeDeath = nullptr,
    float* outMagickaPercentageBeforeDeath = nullptr,
    float* outStaminaPercentageBeforeDeath = nullptr) const;

private:
  std::shared_ptr<PartOne> partOne;
  std::shared_ptr<Networking::IServer> server;
  std::shared_ptr<Networking::MockServer> serverMock;
  std::shared_ptr<ScampServerListener> listener;
  Napi::Env tickEnv;
  Napi::ObjectReference emitter;
  Napi::ObjectReference self;
  Napi::FunctionReference emit;
  std::shared_ptr<spdlog::logger> logger;
  nlohmann::json serverSettings;
  // The ids by plugin that the save driver keeps forms with, and that the
  // gamemode's own saves keep pack entries with (Thornswood #6245). Made
  // once, by GetStableIds.
  std::shared_ptr<const StableIds> stableIds;
  const std::shared_ptr<const StableIds>& GetStableIds();
  GamemodeApi::State gamemodeApiState;
  Napi::Reference<Napi::Value> parsedServerSettings;
  std::shared_ptr<prometheus::Registry> promRegistry;

  std::map<std::string, std::shared_ptr<LocalizationProvider>>
    localizationProviders;
  std::string defaultLanguage;
  std::optional<std::vector<std::string>> cachedAvailableLanguages;

  static Napi::FunctionReference constructor;
  // An NPC's authored AI data (AIDT): aggression, confidence, and its aggro
  // radius (warn, warn or attack, attack), all zero when the behaviour is off
  // (#6493).
  struct NpcAIProfile
  {
    uint8_t aggression = 0;
    uint8_t confidence = 4;
    std::array<uint32_t, 3> aggroRadius{ 0, 0, 0 };
  };
  std::map<uint32_t, std::pair<std::string, NpcAIProfile>> npcAIProfiles;
  std::optional<std::map<uint32_t, std::vector<uint32_t>>> navmeshParents;
  std::map<std::tuple<uint32_t, int16_t, int16_t>, std::vector<uint32_t>> navmeshRegions;
  void EnsureNavmeshIndex();
  // THORNSWOOD (Thornswood #9536). Placed activators whose base is marked
  // Obstacle: the gates, poles and portcullises that cut the navmesh under
  // them in the game. Read once, by place like the navmeshes.
  struct NavmeshObstacle
  {
    uint32_t id = 0, base = 0;
    std::array<float, 3> pos{}, rot{};
    float scale = 1;
    std::array<int16_t, 6> bounds{};
  };
  std::optional<std::map<uint32_t, std::vector<NavmeshObstacle>>> obstacleParents;
  std::map<std::tuple<uint32_t, int16_t, int16_t>, std::vector<NavmeshObstacle>> obstacleRegions;
  void EnsureObstacleIndex();
};
