#pragma once
#include "AnimationSystem.h"
#include "FormDesc.h"
#include "GamemodeApi.h"
#include "HitData.h"
#include "KnownNames.h"
#include "MountAuthority.h"
#include "MpActor.h"
#include "MoveRelayBatch.h"
#include "MpChangeForms.h"
#include "NiPoint3.h"
#include "PartOneListener.h"
#include "ServerState.h"
#include "SpellCastData.h"
#include "WorldState.h"
#include "formulas/IDamageFormula.h"
#include "libespm/Loader.h"
#include <functional>
#include <memory>
#include <nlohmann/json.hpp>
#include <save_storages/ISaveStorage.h>
#include <set>
#include <string_view>
#include <simdjson.h>
#include <spdlog/logger.h>

using ProfileId = int32_t;
class ActionListener;
class MessageSerializer;

class PartOneSendTargetWrapper : public Networking::ISendTarget
{
public:
  explicit PartOneSendTargetWrapper(
    Networking::ISendTarget& underlyingSendTarget_,
    std::function<bool(Networking::UserId)> blocked_ = {});

  void Send(Networking::UserId targetUserId, Networking::PacketData data,
            size_t length, bool reliable) override;

  void Send(Networking::UserId targetUserId, const IMessageBase& message,
            bool reliable);
  void SendObservation(Networking::UserId targetUserId, const IMessageBase& message, bool reliable);
  void CloseObservationConnection(Networking::UserId targetUserId);

  bool IsSendThreadSafe() const override
  {
    return underlyingSendTarget.IsSendThreadSafe();
  }

private:
  Networking::ISendTarget& underlyingSendTarget;
  std::function<bool(Networking::UserId)> blocked;
};

class PartOne
{
public:
  struct Message
  {
    nlohmann::json j;
    std::shared_ptr<IMessageBase> message;
    Networking::UserId userId = Networking::InvalidUserId;
    bool reliable = false;
  };

  using Listener = PartOneListener;

  PartOne(Networking::ISendTarget* sendTarget = nullptr);
  PartOne(std::shared_ptr<Listener> listener,
          Networking::ISendTarget* sendTarget = nullptr);
  ~PartOne();

  void SetSendTarget(Networking::ISendTarget* sendTarget);
  void SetDamageFormula(std::unique_ptr<IDamageFormula> dmgFormula);
  void AddListener(std::shared_ptr<Listener> listener);
  bool IsConnected(Networking::UserId userId) const;
  void Tick();
  FormCallbacks CreateFormCallbacks();
  ActionListener& GetActionListener();

  // THORNSWOOD (Thornswood #9058): moves relayed per network pump, spread
  // over the cores when a batch is big enough (MoveRelayBatch.h).
  MoveRelayBatch& GetMoveRelays();
  const std::vector<std::shared_ptr<Listener>>& GetListeners() const;
  std::vector<Message>& Messages();

  // API
  uint32_t CreateActor(uint32_t formId, const NiPoint3& pos, float angleZ,
                       uint32_t cellOrWorld, ProfileId profileId = -1);
  void SetUserActor(Networking::UserId userId, uint32_t actorFormId);
  // ONE SHOT, 23 Dec 2026, deleted in the next release (Thornswood #8157).
  // Before session properties every gamemode property was saved, so a
  // character saved before then can still hold a value under a name that is
  // a session property now, and that saved copy was sent to its owner's
  // game at every login. The gamemode's makeProperty calls this once for
  // each session property it makes, at server start: every character's
  // saved value of that name is taken out and the character saved without
  // it. Answers how many characters held one.
  size_t ForgetSavedValuesOf(const std::string& propertyName);
  void SetRealmClock(const GameClock::RealmClock::Settings& settings);
  uint32_t GetUserActor(Networking::UserId userId);
  std::string GetUserGuid(Networking::UserId userId);
  Networking::UserId GetUserByActor(uint32_t formId);
  void DestroyActor(uint32_t actorFormId);
  void SetRaceMenuOpen(uint32_t formId, bool open);
  void SendCustomPacket(Networking::UserId userId,
                        const std::string& jContent);
  // Server-only, read-only observer data channel; never attaches an actor as
  // a listener, moves the owner's character, or starts a cell load.
  bool BeginObservation(Networking::UserId userId, uint32_t targetActor, bool detached = false);
  bool RenewObservation(Networking::UserId userId, uint32_t targetActor);
  bool EndObservation(Networking::UserId userId);
  bool IsObserving(Networking::UserId userId) const;
  bool IsDetachedObserving(Networking::UserId userId) const;
  bool CloseObservationFromClient(Networking::UserId userId, std::string_view session);

  std::string GetActorName(uint32_t actorFormId);
  NiPoint3 GetActorPos(uint32_t actorFormId);
  uint32_t GetActorCellOrWorld(uint32_t actorFormId);
  const std::set<uint32_t>& GetActorsByProfileId(ProfileId profileId);
  void SetEnabled(uint32_t actorFormId, bool enabled);
  // THORNSWOOD (Thornswood #10547). WorldState::SetMemberRobes and
  // SetOwnRobes, told at once to every game the change reaches.
  void SetMemberRobes(const std::vector<uint32_t>& formIds);
  void SetOwnRobes(uint32_t actorFormId, const std::vector<uint32_t>& formIds);

  using OnActorStreamIn = std::function<void(const MpActor& emitter,
                                             const MpObjectReference& listener,
                                             CreateActorMessage& message)>;
  void SetOnActorStreamIn(OnActorStreamIn callback);

  void AttachEspm(espm::Loader* espm);
  void AttachSaveStorage(
    std::shared_ptr<
      Viet::ISaveStorage<MpChangeForm, FormDesc, std::vector<FormDesc>>>
      saveStorage);
  espm::Loader& GetEspm() const;
  bool HasEspm() const;
  void AttachLogger(std::shared_ptr<spdlog::logger> logger);
  spdlog::logger& GetLogger();

  static void HandlePacket(void* partOneInstance, Networking::UserId userId,
                           Networking::PacketType packetType,
                           Networking::PacketData data, size_t length);

  WorldState worldState;
  ServerState serverState;
  AnimationSystem animationSystem;
  // THORNSWOOD (Thornswood #7476): whose name each person's game is told.
  KnownNames knownNames;
  MountAuthority mounts;

  PartOneSendTargetWrapper& GetSendTarget() const;

  float CalculateDamage(const MpActor& aggressor, const MpActor& target,
                        const HitData& hitData) const;

  // THORNSWOOD (Thornswood #10527). See BlowDamage in IDamageFormula.h.
  BlowDamage CalculateBlow(const MpActor& aggressor, const MpActor& target,
                           const HitData& hitData) const;

  float CalculateDamage(const MpActor& aggressor, const MpActor& target,
                        const SpellCastData& spellCastData) const;

  void NotifyGamemodeApiStateChanged(
    const GamemodeApi::State& newState) noexcept;

  void SetPrivateKey(const std::string& keyId, const std::string& pkeyPem);

  void EnableGamemodeDataUpdatesBroadcast(bool enable);

  void SetPacketHistoryRecording(Networking::UserId userId, bool value);
  PacketHistory GetPacketHistory(Networking::UserId userId);
  void ClearPacketHistory(Networking::UserId userId);
  void RequestPacketHistoryPlayback(Networking::UserId userId,
                                    const PacketHistory& history);

  void SendHostStop(Networking::UserId badHosterUserId,
                    MpObjectReference& remote);

  static MessageSerializer& GetMessageSerializerInstance();

private:
  void Init();

  enum class UserType
  {
    User,
    Bot
  };

  void AddUser(Networking::UserId userId, UserType userType,
               const std::string& guid);

  void HandleMessagePacket(Networking::UserId userId,
                           Networking::PacketData data, size_t length);

  void InitActionListener();

  void TickPacketHistoryPlaybacks();
  void TickDeferredMessages();
  void TickObservations();
  bool RestoreObservationFromClient(Networking::UserId userId, std::string_view session);
  bool FinishObservationRestore(Networking::UserId userId, std::string_view session);
  void SendObservationPacket(Networking::UserId userId, const nlohmann::json& packet, bool reliable);

  std::string SignJavaScriptSources(const std::string& src) const;

  struct Impl;
  std::shared_ptr<Impl> pImpl;
};
