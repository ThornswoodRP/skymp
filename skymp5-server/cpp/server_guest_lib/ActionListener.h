#pragma once
#include "ServerNpcSpells.h"
#include "AnimationData.h"
#include "ConsoleCommands.h"
#include "CraftService.h"
#include "Messages.h"
#include "MpActor.h"
#include "PartOne.h"
#include "RawMessageData.h"
#include "SpellCastData.h"
#include "SweetHidePlayerNamesService.h"
#include "libespm/Loader.h"
#include <memory>

class ServerState;
class WorldState;
struct ActorValues;

class ActionListener
{
public:
  ActionListener(PartOne& partOne_)
    : partOne(partOne_)
  {
    craftService = std::make_shared<CraftService>(partOne_);
    sweetHidePlayerNamesService =
      std::make_shared<SweetHidePlayerNamesService>(partOne_);
  }

  // Sends the moves queued in this network pump (Thornswood #9058).
  void FlushMoveRelays();

  virtual void OnCustomPacket(const RawMessageData& rawMsgData,
                              const CustomPacketMessage& msg);

  virtual void OnUpdateMovement(const RawMessageData& rawMsgData,
                                const UpdateMovementMessage& msg);

  virtual void OnUpdateAnimation(const RawMessageData& rawMsgData,
                                 const UpdateAnimationMessage& msg);
  virtual void OnUpdateAppearance(const RawMessageData& rawMsgData,
                                  const UpdateAppearanceMessage& msg);
  virtual void OnUpdateEquipment(const RawMessageData& rawMsgData,
                                 const UpdateEquipmentMessage& msg);

  virtual void OnActivate(const RawMessageData& rawMsgData,
                          const ActivateMessage& msg);

  virtual void OnPutItem(const RawMessageData& rawMsgData,
                         const PutItemMessage& msg);
  virtual void OnTakeItem(const RawMessageData& rawMsgData,
                          const TakeItemMessage& msg);
  virtual void OnDropItem(const RawMessageData& rawMsgData,
                          const DropItemMessage& msg);
  virtual void OnDropNamedItem(const RawMessageData& rawMsgData,
                               const DropNamedItemMessage& msg);

  virtual void OnPlayerBowShot(const RawMessageData& rawMsgData,
                               const PlayerBowShotMessage& msg);

  // THORNSWOOD (Thornswood #8993). The shooter's game says where its arrow
  // came to rest; the server puts it there for everybody.
  virtual void OnArrowLanded(const RawMessageData& rawMsgData,
                             const ArrowLandedMessage& msg);

  // THORNSWOOD (Thornswood #9062). A lock the server keeps shut opened in
  // the person's game; the server opens it for everybody if they could have.
  virtual void OnOpenLock(const RawMessageData& rawMsgData,
                          const OpenLockMessage& msg);

  // THORNSWOOD (Thornswood #9463). Lockpicks broke in the person's
  // lockpicking game; the server takes them from its copy of the pack.
  virtual void OnBreakLockpick(const RawMessageData& rawMsgData,
                               const BreakLockpickMessage& msg);

  // THORNSWOOD (Thornswood #10529). The person put a poison on the weapon in
  // their hand; the server takes the bottle and keeps the poison on it.
  virtual void OnPoisonWeapon(const RawMessageData& rawMsgData,
                              const PoisonWeaponMessage& msg);

  // THORNSWOOD (Thornswood #10528). The person used a filled soul gem on an
  // enchanted weapon; the server spends the gem and fills the weapon.
  virtual void OnRefillWeapon(const RawMessageData& rawMsgData,
                              const RefillWeaponMessage& msg);

  // THORNSWOOD (Thornswood #8991). A trap's moving part touched the person;
  // the trap's scripts hear OnTrapHitStart, OnTrapHit or OnTrapHitStop.
  virtual void OnTrapHit(const RawMessageData& rawMsgData,
                         const TrapHitMessage& msg);

  virtual void OnFinishSpSnippet(const RawMessageData& rawMsgData,
                                 const FinishSpSnippetMessage& msg);

  virtual void OnEquip(const RawMessageData& rawMsgData,
                       const OnEquipMessage& msg);

  virtual void OnConsoleCommand(const RawMessageData& rawMsgData,
                                const ConsoleCommandMessage& msg);

  virtual void OnCraftItem(const RawMessageData& rawMsgData,
                           const CraftItemMessage& msg);

  virtual void OnHostAttempt(const RawMessageData& rawMsgData,
                             const HostMessage& msg);

  virtual void OnCustomEvent(const RawMessageData& rawMsgData,
                             const CustomEventMessage& msg);

  void OnFallLanding(const RawMessageData& rawMsgData,
                     const FallLandingMessage& msg);
  void OnFallHealth(const RawMessageData& rawMsgData,
                    const FallHealthMessage& msg);

  void OnFallResync(const RawMessageData& rawMsgData,
                    const FallResyncMessage& msg);
  void OnAfterFallValues(const RawMessageData& rawMsgData,
                         const AfterFallValuesMessage& msg);
  virtual void OnChangeValues(const RawMessageData& rawMsgData,
                              const ChangeValuesMessage& msg);

  virtual void OnHit(const RawMessageData& rawMsgData, const HitMessage& msg);

  // Thornswood #10552. What a server NPC does in melee: its ordinary swing,
  // one of its race's power attacks, or one of its bashes. The hit says
  // which, as a person's does, so the damage, OnHit and the gamemode take it
  // alike.
  enum class ServerNpcBlow
  {
    Swing,
    Power,
    Bash
  };
  bool ServerNpcAttack(uint32_t aggressorId, uint32_t targetId,
                       ServerNpcBlow blow = ServerNpcBlow::Swing);
  // Which of them its race and what it holds give it, and whether it has a
  // shield to raise (MpActor::SetServerBlocking).
  struct ServerNpcMoves
  {
    bool power = false;
    bool bash = false;
    bool shield = false;
  };
  ServerNpcMoves GetServerNpcMoves(const MpActor& actor) const;
  // Thornswood #10192. A server NPC shoots its bow or crossbow at the
  // target. How many milliseconds what it does now takes (getting the bow
  // out, or the shot, also one begun before), during which it stands where
  // it is; 0 when it has no shot to make.
  uint32_t ServerNpcShoot(uint32_t aggressorId, uint32_t targetId);
  // How far off the actor can shoot what it holds, 0 when it can't.
  static float GetServerNpcShotRange(const MpActor& actor);
  // An archer with a melee weapon in its hands: how far off it could shoot
  // the bow in its pack. 0 for anybody whose best weapon is no bow.
  static float GetServerNpcSpareShotRange(const MpActor& actor);
  // An archer with its bow in its hands and a melee weapon in its pack.
  static bool HasServerNpcSpareBlade(const MpActor& actor);
  // It takes the other one of the two. False when it has no other, or is in
  // the middle of a swing or a shot.
  bool ServerNpcSwapWeapon(uint32_t actorId);
  // Thornswood #10536. A server NPC casts one of its own spells
  // (ServerNpcSpells::Of): at the target, or on itself when the target is
  // the NPC. One that is held (a stream, a ward, Healing) is held for that
  // many seconds. How many milliseconds what it does now takes (getting its
  // hands or the spell ready, or the cast, also one begun before), during
  // which it stands where it is; 0 when it has no such cast to make.
  uint32_t ServerNpcCast(uint32_t casterId, uint32_t targetId,
                         uint32_t spellId, float seconds);

  virtual void OnUpdateAnimVariables(const RawMessageData& rawMsgData,
                                     const UpdateAnimVariablesMessage& msg);

  virtual void OnSpellCast(const RawMessageData& rawMsgData,
                           const SpellCastMessage& msg);

  virtual void OnUnknown(const RawMessageData& rawMsgData);

  // for CraftTest.cpp
  const std::shared_ptr<CraftService>& GetCraftService() noexcept
  {
    return craftService;
  }

private:
  void ApplyValues(MpActor* actor, const ChangeValuesMessage::Data& data,
                   bool freshLoss);
  void OnSpellHit(MpActor* aggressor, MpObjectReference* targetRef,
                  const HitData& hitData);
  // pacedByServer: a server NPC's blow, landed at its attack's hit frame
  // (ServerNpcAttack), which the swing pacing a client's hit is held to
  // does not apply to.
  void OnWeaponHit(MpActor* aggressor, MpObjectReference* targetRef,
                   HitData hitData, bool isUnarmed, bool pacedByServer = false);
  // Thornswood #9823. Cleave: the others a two-handed power attack lands on.
  void SweepBlow(MpActor& aggressor, uint32_t struckId, const HitData& struck);
  // Thornswood #8986. A server NPC's blow at its swing's hit frame.
  void LandServerNpcBlow(uint32_t aggressorId, uint64_t aggressorRuntime,
                         uint64_t swing, uint32_t targetId,
                         uint64_t targetLife, const HitData& hit);
  // Thornswood #10192. The arrow leaves a server NPC's bow, reaches another
  // NPC, or is reported by the person it hit.
  void LooseServerNpcShot(uint32_t aggressorId, uint64_t aggressorRuntime,
                          uint64_t swing, uint32_t targetId,
                          uint64_t targetLife);
  void LandServerNpcShot(uint32_t aggressorId, uint64_t aggressorRuntime,
                         uint32_t targetId, uint64_t targetLife,
                         uint32_t weaponId);
  bool TakeServerNpcShotHit(MpActor& aggressor, MpActor& reporter,
                            const HitData& reported);

  // Thornswood #10536. A server NPC's cast: what it is and whose, for the
  // timers it runs on.
  struct ServerNpcCasting
  {
    uint32_t casterId = 0;
    uint64_t casterRuntime = 0;
    uint64_t swing = 0;
    uint32_t targetId = 0;
    uint64_t targetLife = 0;
    ServerNpcSpells::Spell spell;
    float seconds = 0.f;
  };
  // The caster and target when the cast is still theirs to make.
  std::pair<MpActor*, MpActor*> FindServerNpcCast(
    const ServerNpcCasting& casting) const;
  void PlayServerNpcEvent(MpActor& actor, const char* eventName);
  void ReadyServerNpcSpell(const ServerNpcCasting& casting);
  void ReleaseServerNpcSpell(const ServerNpcCasting& casting);
  void HoldServerNpcStream(const ServerNpcCasting& casting);
  // It reaches another NPC. A person's own game says when it reaches them.
  void LandServerNpcSpell(const ServerNpcCasting& casting);
  bool TakeServerNpcSpellHit(MpActor& aggressor, MpActor& reporter,
                             const HitData& reported);

  void SendPapyrusOnHitEvent(MpActor* aggressor, MpObjectReference* target,
                             const HitData& hitData);

  // Returns user's actor if there is attached one
  MpActor* SendToNeighbours(uint32_t idx, Networking::UserId userId,
                            Networking::PacketData data, size_t length,
                            bool reliable);

  MpActor* SendToNeighbours(uint32_t idx, const RawMessageData& rawMsgData,
                            bool reliable = false);

  // Sends a server-built message instead of the client's bytes, to the same
  // neighbours and under the same checks.
  MpActor* SendToNeighbours(uint32_t idx, Networking::UserId userId,
                            const IMessageBase& message, bool reliable);

  // The checks SendToNeighbours makes; returns the target actor or nullptr.
  MpActor* NeighboursTarget(uint32_t idx, Networking::UserId userId);

  // THORNSWOOD (Thornswood #6247). Passes a move on to everybody who sees
  // the actor, numbered by the server, reliably when it is the client's last
  // until something changes.
  void RelayMove(MpActor& actor, const UpdateMovementMessage& msg,
                 Networking::UserId senderUserId);

  // THORNSWOOD (Thornswood #6247). Whether hosterId is a person in the
  // world who can still see remote, so still able to run it.
  bool IsHosting(uint32_t hosterId, MpObjectReference& remote);

  PartOne& partOne;

  // TODO: inverse dependency
  std::shared_ptr<CraftService> craftService;
  std::shared_ptr<SweetHidePlayerNamesService> sweetHidePlayerNamesService;
};
