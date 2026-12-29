#include "ActionListener.h"
#include "SpellLanding.h"
#include "SpellEffects.h"
#include "SpellHolds.h"
#include "SpellValues.h"
#include "SpellWards.h"
#include <functional>
#include "SpellcastingRobes.h"
#include "ActorCombatValues.h"
#include "AnimationSystem.h"
#include "ConditionsEvaluator.h"
#include "ConsoleCommands.h"
#include "CropRegeneration.h"
#include "Exceptions.h"
#include "GetBaseActorValues.h"
#include "HitData.h"
#include "HitMods.h"
#include "HeavyArmourSwimming.h"
#include "KillMoves.h"
#include "MagicEffectScripts.h"
#include "MathUtils.h"
#include "MovementValidation.h"
#include "MpObjectReference.h"
#include "MsgType.h"
#include "Overloaded.h"
#include "PerkEntryPoints.h"
#include "WeaponCharge.h"
#include "WeaponMagic.h"
#include "WorldState.h"
#include "gamemode_events/BlowEvent.h"
#include "gamemode_events/CustomEvent.h"
#include "gamemode_events/EatItemEvent.h"
#include "gamemode_events/SpellCastEvent.h"
#include "gamemode_events/UpdateAppearanceAttemptEvent.h"
#include "gamemode_events/EquipItemAttemptEvent.h"
#include "gamemode_events/UpdateEquipmentAttemptEvent.h"
#include "gamemode_events/WeaponPoisonedEvent.h"
#include "gamemode_events/WardHitEvent.h"
#include "script_objects/EspmGameObject.h"
#include "libespm/MGEF.h"
#include "libespm/PROJ.h"
#include "libespm/espm.h"
#include "libespm/RACE.h"
#include "libespm/SPEL.h"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <fmt/format.h>
#include <fmt/ranges.h>
#include <functional>
#include <iterator>
#include <limits>
#include <optional>
#include <random>
#include <spdlog/spdlog.h>
#include <unordered_set>

#include "CustomPacketMessage.h"
#include "HostStartMessage.h"
#include "HostStopMessage.h"
#include "MessageSerializerFactory.h"
#include <slikenet/BitStream.h>
#include "SpSnippet.h"
#include "UpdateAnimVariablesMessage.h"
#include "UpdateEquipmentMessage.h"

namespace {
constexpr uint32_t kBoundArrow = 0x10b0a7; // Skyrim.esm
}

namespace FormIdCasts {
uint32_t LongToNormal(uint64_t longFormId)
{
  return static_cast<uint32_t>(longFormId % 0x100000000);
}
}

MpActor* ActionListener::NeighboursTarget(uint32_t idx,
                                          Networking::UserId userId)
{
  MpActor* myActor = partOne.serverState.ActorByUser(userId);
  // The old behavior is doing nothing in that case. This is covered by tests
  if (!myActor) {
    spdlog::warn("SendToNeighbours - No actor assigned to user");
    return nullptr;
  }

  MpForm* form = partOne.worldState.LookupFormByIdx(idx);
  MpActor* actor = form ? form->AsActor() : nullptr;
  if (!actor) {
    spdlog::error("SendToNeighbours - Target actor doesn't exist");
    return nullptr;
  }

  if (actor->IsServerControlled()) {
    partOne.SendHostStop(userId, *actor);
    return nullptr;
  }

  if (idx != myActor->GetIdx()) {
    // Possible fix for "players link to each other" bug
    // See also PartOne::SetUserActor
    Networking::UserId actorsOwningUserId =
      partOne.serverState.UserByActor(actor);
    if (actorsOwningUserId != Networking::InvalidUserId) {
      spdlog::error("SendToNeighbours - No permission to update actor {:x} "
                    "(already owned by user {})",
                    actor->GetFormId(), actorsOwningUserId);
      partOne.SendHostStop(userId, *actor);

      partOne.worldState.hosters.erase(actor->GetFormId());
      return nullptr;
    }

    auto it = partOne.worldState.hosters.find(actor->GetFormId());
    if (it == partOne.worldState.hosters.end() ||
        it->second != myActor->GetFormId()) {
      if (idx == 0) {
        spdlog::warn("SendToNeighbours - idx=0, <Message>::ReadJson or "
                     "similar is probably incorrect");
      }
      spdlog::error(
        "SendToNeighbours - No permission to update actor {:x} (not a hoster)",
        actor->GetFormId());
      partOne.SendHostStop(userId, *actor);
      return nullptr;
    }
  }

  return actor;
}

MpActor* ActionListener::SendToNeighbours(uint32_t idx,
                                          Networking::UserId userId,
                                          Networking::PacketData data,
                                          size_t length, bool reliable)
{
  MpActor* actor = NeighboursTarget(idx, userId);
  if (!actor) {
    return nullptr;
  }

  for (auto listener : actor->GetActorListeners()) {
    auto targetuserId = partOne.serverState.UserByActor(listener);
    if (targetuserId != Networking::InvalidUserId) {
      partOne.GetSendTarget().Send(targetuserId, data, length, reliable);
    }
  }

  return actor;
}

MpActor* ActionListener::SendToNeighbours(uint32_t idx,
                                          Networking::UserId userId,
                                          const IMessageBase& message,
                                          bool reliable)
{
  MpActor* actor = NeighboursTarget(idx, userId);
  if (!actor) {
    return nullptr;
  }

  for (auto listener : actor->GetActorListeners()) {
    auto targetuserId = partOne.serverState.UserByActor(listener);
    if (targetuserId != Networking::InvalidUserId) {
      listener->SendToUser(message, reliable);
    }
  }

  return actor;
}

MpActor* ActionListener::SendToNeighbours(uint32_t idx,
                                          const RawMessageData& rawMsgData,
                                          bool reliable)
{
  return SendToNeighbours(idx, rawMsgData.userId, rawMsgData.unparsed,
                          rawMsgData.unparsedLength, reliable);
}

void ActionListener::OnCustomPacket(const RawMessageData& rawMsgData,
                                    const CustomPacketMessage& msg)
{
  simdjson::dom::parser parser;
  auto content = parser.parse(msg.contentJsonDump).value();

  // THORNSWOOD PATCH (Thornswood #3161). The client says the person got up
  // from a bench: its menu closed. The crafts still being worked for them
  // stop. See CraftService::OnCraftItem.
  auto packetType = content["customPacketType"].get_string();
  if (!packetType.error() && packetType.value() == "mountState") {
    auto horse = content["horseId"].get_uint64();
    if (!horse.error() && horse.value() <= std::numeric_limits<uint32_t>::max()) {
      if (auto* rider = partOne.serverState.ActorByUser(rawMsgData.userId)) {
        partOne.mounts.Confirm(partOne, *rider, static_cast<uint32_t>(horse.value()));
      }
    }
    return;
  }
  if (!packetType.error() && packetType.value() == "craftLeave") {
    craftService->StopWork(rawMsgData.userId);
    return;
  }

  // THORNSWOOD PATCH (Thornswood #4579). A disenchant at an arcane enchanter,
  // which no craft ever carries. See CraftService::Disenchant.
  if (!packetType.error() && packetType.value() == "disenchant") {
    auto workbench = content["workbench"].get_uint64();
    auto baseId = content["baseId"].get_uint64();
    if (workbench.error() || baseId.error() ||
        workbench.value() > std::numeric_limits<uint32_t>::max() ||
        baseId.value() > std::numeric_limits<uint32_t>::max()) {
      spdlog::warn("ActionListener::OnCustomPacket - a disenchant from user "
                   "{} names no workbench or piece",
                   rawMsgData.userId);
      return;
    }
    craftService->Disenchant(rawMsgData.userId,
                             static_cast<uint32_t>(workbench.value()),
                             static_cast<uint32_t>(baseId.value()));
    return;
  }

  for (auto& listener : partOne.GetListeners()) {
    listener->OnCustomPacket(rawMsgData.userId, content);
  }
}

void ActionListener::FlushMoveRelays()
{
  partOne.GetMoveRelays().Flush();
}

void ActionListener::OnUpdateMovement(const RawMessageData& rawMsgData,
                                      const UpdateMovementMessage& msg)
{
  // THORNSWOOD #1932. A packet the client sent for its own character before
  // carrying out the newest teleport the server gave it reports the place it
  // was told to leave. Validating it can only produce another teleport to the
  // same spot, and passing it on shows the neighbours that place: on dev on
  // 5 Oct 2026 a 48 s stall left 232 such packets queued behind a door
  // activation, the server answered every one with a TeleportMessage2, and
  // the client logged 233 teleports to the door's destination in 0.54 s. The
  // first packet sent after the client carries the teleport out echoes its
  // number and is handled as before, so a move that did not happen still
  // gets exactly one new correction.
  MpActor* myActor = partOne.serverState.ActorByUser(rawMsgData.userId);
  if (myActor && myActor->GetIdx() == msg.idx &&
      myActor->IsSentBeforeNewestTeleport(msg.data.teleportSeq)) {
    return;
  }

  // THORNSWOOD (Thornswood #10234). A ridden horse is moved by its rider's
  // game and stays the server's in everything else, so it is not a hosted NPC.
  if (myActor && partOne.mounts.UpdateHorse(partOne, *myActor,
                                            rawMsgData.userId, msg)) {
    return;
  }

  // THORNSWOOD (Thornswood #6247). Moves come when they change, not every
  // 130 ms, so a move that was overtaken on the way must not land after the
  // newer one: nothing would come after it to put the actor right.
  auto actor = NeighboursTarget(msg.idx, rawMsgData.userId);
  if (actor && !actor->TakeClientMove(rawMsgData.userId, msg.data.moveSeq)) {
    return;
  }
  if (actor) {
    bool teleportFlag = actor->GetTeleportFlag();
    actor->SetTeleportFlag(false);

    static const NiPoint3 kInfinityPos = {
      std::numeric_limits<float>::infinity(),
      std::numeric_limits<float>::infinity(),
      std::numeric_limits<float>::infinity()
    };

    auto& espmFiles = actor->GetParent()->espmFiles;

    const auto& currentPos = actor->GetPos();
    const auto& currentRot = actor->GetAngle();
    const auto& currentCellOrWorld = actor->GetCellOrWorld();

    const NiPoint3 nextPos{ msg.data.pos[0], msg.data.pos[1], msg.data.pos[2] };
    const NiPoint3 nextRot{ msg.data.rot[0], msg.data.rot[1], msg.data.rot[2] };
    const bool validNumbers = MovementValidation::FinitePose(nextPos, nextRot) &&
      std::isfinite(msg.data.direction) && std::isfinite(msg.data.speed) &&
      std::isfinite(msg.data.healthPercentage) &&
      (!msg.data.lookAt || std::all_of(msg.data.lookAt->begin(), msg.data.lookAt->end(),
                                      [](float value) { return std::isfinite(value); }));
    if (!MovementValidation::Validate(
          partOne, currentPos, currentRot, currentCellOrWorld,
          teleportFlag || !validNumbers ? kInfinityPos : nextPos,
          FormDesc::FromFormId(msg.data.worldOrCell, espmFiles),
          rawMsgData.userId, actor, espmFiles, msg.data.teleportSeq)) {
      return;
    }

    // Only admitted poses reach observers, mount authority and saved state.
    // Relaying before the distance/world checks let refused client samples
    // displace the remote view despite the server correcting the sender.
    RelayMove(*actor, msg, rawMsgData.userId);
    if (actor == myActor) {
      HeavyArmourSwimming::Reconcile(*actor, msg.data.worldOrCell,
        NiPoint3{msg.data.pos[0], msg.data.pos[1], msg.data.pos[2]});
    }

    if (!msg.data.isBlocking) {
      actor->IncreaseBlockCount();
    } else {
      actor->ResetBlockCount();
    }

    actor->SetPos(nextPos, SetPosMode::CalledByUpdateMovement);
    actor->SetAngle(nextRot, SetAngleMode::CalledByUpdateMovement);
    actor->SetAnimationVariableBool(
      AnimationVariableBool::kVariable_bInJumpState, msg.data.isInJumpState);
    actor->SetAnimationVariableBool(
      AnimationVariableBool::kVariable__skymp_isWeapDrawn,
      msg.data.isWeapDrawn);
    actor->SetAnimationVariableBool(
      AnimationVariableBool::kVariable_IsBlocking, msg.data.isBlocking);
    actor->SetAnimationVariableBool(
      AnimationVariableBool::kVariable_IsSneaking, msg.data.isSneaking);
    // Use a sample that passed ordering and, for its own character, the
    // teleport fence. Legacy packets can still update the other variables.
    if (msg.data.moveSeq && (actor != myActor || msg.data.teleportSeq)) {
      actor->SetAnimationVariableBool(
        AnimationVariableBool::kVariable_IsSprinting,
        msg.data.runMode == "Sprinting" && !actor->IsDead() &&
          !actor->IsDisabled());
    }

    if (actor->GetBlockCount() == 5) {
      actor->SetIsBlockActive(false);
      actor->ResetBlockCount();
    }

    if (msg.data.runMode != "Standing") {
      actor->SetLastAnimEvent(std::nullopt);
    }
  }
}

void ActionListener::RelayMove(MpActor& actor,
                               const UpdateMovementMessage& msg,
                               Networking::UserId senderUserId)
{
  // Passed on numbered by the server (MpActor::NumberRelayedMove), so every
  // reader can drop an overtaken one without knowing who sent it: the
  // person, or whichever game hosts the NPC at the time. The teleport number
  // is between the client and the server, so it is not passed on.
  UpdateMovementMessage forwarded = msg;
  forwarded.data.moveSeq = actor.NumberRelayedMove();
  forwarded.data.teleportSeq = std::nullopt;

  // A move the client says is the last until something changes goes
  // reliably, because nothing replaces it; the ones before it are replaced
  // 130 ms later, so they go unreliably.
  const bool reliable = forwarded.data.settled.value_or(false);

  SLNet::BitStream stream;
  PartOne::GetMessageSerializerInstance().Serialize(forwarded, stream);
  const auto data =
    reinterpret_cast<Networking::PacketData>(stream.GetData());
  const auto length = stream.GetNumberOfBytesUsed();

  // To whom, and from which thread, is MoveRelayBatch's: a person far from
  // the mover is sent fewer of its moves (MoveInterest, Thornswood #9058),
  // never the settled one, never back to the sender (#6251).
  partOne.GetMoveRelays().Relay(
    actor, senderUserId, reliable, msg.data.isWeapDrawn,
    NiPoint3{ msg.data.pos[0], msg.data.pos[1], msg.data.pos[2] },
    *forwarded.data.moveSeq, data, length);
}

void ActionListener::OnUpdateAnimation(const RawMessageData& rawMsgData,
                                       const UpdateAnimationMessage& msg)
{
  MpActor* myActor = partOne.serverState.ActorByUser(rawMsgData.userId);
  if (!myActor) {
    return;
  }

  // Thornswood #9525. Preserve the player's ordered bed transitions on
  // the second hop too. A movement sample cannot distinguish these poses.
  const auto& name = msg.data.animEventName;
  const bool bed = name == "IdleBedLeftEnterStart" ||
    name == "IdleBedRightEnterStart" || name == "IdleBedExitStart";
  auto targetActor = SendToNeighbours(msg.idx, rawMsgData, bed);

  if (!targetActor) {
    return;
  }

  // Only process animation system and set last anim event for player's actor
  if (targetActor != myActor) {
    return;
  }

  // Thornswood #9823. attackStart, attackStartLeftHand, AttackStartH2HRight,
  // attackPowerStartForward and the rest: a swing begins.
  std::string event = msg.data.animEventName;
  std::transform(event.begin(), event.end(), event.begin(),
                 [](unsigned char c) { return std::tolower(c); });
  if (event.rfind("attackstart", 0) == 0 ||
      event.rfind("attackpowerstart", 0) == 0) {
    myActor->RememberSwing();
    myActor->EndSpellHold(SpellHolds::Kind::Invisible);
    // Thornswood #10588. A person's game tells when a swing begins, not when
    // it would hit: their effects hear of the swing here (Enfeeble).
    partOne.worldState.GetMagicEffectScripts().OnAnimationEvent(
      myActor->GetFormId(), "HitFrame");
  }
  // Thornswood #10550. bashStart, bashPowerStart, bowAttackStart and
  // crossbowAttackStart begin no swing, and end being invisible as one does.
  if (event.rfind("bash", 0) == 0 || event.rfind("bowattack", 0) == 0 ||
      event.rfind("crossbowattack", 0) == 0) {
    myActor->EndSpellHold(SpellHolds::Kind::Invisible);
  }

  partOne.animationSystem.Process(targetActor, msg.data);
  targetActor->SetLastAnimEvent(msg.data);
}

namespace {
float ClampAppearanceWeight(float weight)
{
  if (!std::isfinite(weight)) {
    return 0.f;
  }
  return std::clamp(weight, 0.f, 100.f);
}

}

void ActionListener::OnUpdateAppearance(const RawMessageData& rawMsgData,
                                        const UpdateAppearanceMessage& msg)
{
  MpActor* actor = partOne.serverState.ActorByUser(rawMsgData.userId);
  if (!actor || !msg.data.has_value()) {
    return;
  }
  if (msg.idx != actor->GetIdx()) {
    return;
  }

  const bool menuOpen = actor->IsRaceMenuOpen();
  const bool isAllowed = menuOpen &&
    (!partOne.worldState.HasEspm() ||
     partOne.worldState.IsLoadedRace(msg.data->raceId));
  if (menuOpen && !isAllowed) {
    spdlog::warn("Appearance for {:x} names an unavailable race {:x}",
                 actor->GetFormId(), msg.data->raceId);
  }

  if (isAllowed) {
    // Neighbours get the parsed and checked appearance, never the client's
    // raw bytes: the weight is held to the race menu's 0 to 100 and fields
    // the engine does not know are not passed on (Thornswood #1005).
    Appearance checked = msg.data.value();
    checked.weight = ClampAppearanceWeight(checked.weight);

    actor->SetRaceMenuOpen(false);
    actor->SetAppearance(&checked);

    // THORNSWOOD (Thornswood #7476): each neighbour's own copy, with the
    // name its game may be told. See KnownNames.h.
    if (MpActor* target = NeighboursTarget(msg.idx, rawMsgData.userId)) {
      for (auto listener : target->GetActorListeners()) {
        if (partOne.serverState.UserByActor(listener) ==
            Networking::InvalidUserId) {
          continue;
        }
        UpdateAppearanceMessage forwarded;
        forwarded.idx = msg.idx;
        forwarded.data = checked;
        partOne.knownNames.Apply(*target, *listener, *forwarded.data);
        listener->SendToUser(forwarded, true);
      }
    }
  }

  UpdateAppearanceAttemptEvent updateAppearanceAttemptEvent(
    actor, msg.data.value(), isAllowed);
  updateAppearanceAttemptEvent.Fire(actor->GetParent());
}

void ActionListener::OnUpdateEquipment(const RawMessageData& rawMsgData,
                                       const UpdateEquipmentMessage& msg)
{
  MpActor* actor = partOne.serverState.ActorByUser(rawMsgData.userId);
  if (!actor) {
    return;
  }

  if (msg.idx != actor->GetIdx()) {
    return;
  }
  bool isAllowed = true;
  const auto actorFormId = actor->GetFormId();
  // THORNSWOOD. A copy, not a reference. SetEquipment further down stores
  // `data` itself, so anything dropped out of a separate filtered view would
  // have been logged as dropped and then saved anyway. Filtering has to happen
  // in the thing that gets stored.
  Equipment data = msg.data;
  Inventory& equipmentInv = data.inv;
  uint32_t leftSpell = data.leftSpell.value_or(0);
  uint32_t rightSpell = data.rightSpell.value_or(0);
  uint32_t voiceSpell = data.voiceSpell.value_or(0);
  uint32_t instantSpell = data.instantSpell.value_or(0);

  enum class SpellSlotId : size_t
  {
    Left = 0,
    Right,
    Voice,
    Instant,
    kCount
  };

  std::array<uint32_t, static_cast<size_t>(SpellSlotId::kCount)>
    spellIdsToRemove = {};

  // THORNSWOOD. The two gates below are why mod gear and mod spells will not
  // stay on. Both are settings now, both still default to upstream behaviour.
  //
  // equipmentSpellCheckEnabled: a spell the server did not grant is refused
  // and a RemoveSpell snippet is sent back. Every spell out of Odin,
  // Apocalypse and Triumvirate learned from a tome in the world is one the
  // server never saw, so it comes straight back off the hand.
  //
  // equipmentSlotCheckEnabled: see further down. That one is the gear strip.
  const bool tsSpellCheck =
    actor->HasAuthoritativeSpellList() || !actor->GetParent() ||
    actor->GetParent()->equipmentSpellCheckEnabled;

  if (tsSpellCheck && leftSpell > 0 && !actor->IsSpellLearned(leftSpell)) {
    spdlog::warn("ActionListener::OnUpdateEquipment {:x} - rejected equipment "
                 "update: spell {:x} is not learned",
                 actorFormId, leftSpell);
    isAllowed = false;
    spellIdsToRemove[static_cast<size_t>(SpellSlotId::Left)] = leftSpell;
  }

  if (tsSpellCheck && rightSpell > 0 && !actor->IsSpellLearned(rightSpell)) {
    spdlog::warn("ActionListener::OnUpdateEquipment {:x} - rejected equipment "
                 "update: spell {:x} is not learned",
                 actorFormId, rightSpell);
    isAllowed = false;
    spellIdsToRemove[static_cast<size_t>(SpellSlotId::Right)] = rightSpell;
  }

  if (tsSpellCheck && voiceSpell > 0 && !actor->IsSpellLearned(voiceSpell)) {
    spdlog::warn("ActionListener::OnUpdateEquipment {:x} - rejected equipment "
                 "update: spell {:x} is not learned",
                 actorFormId, voiceSpell);
    isAllowed = false;
    spellIdsToRemove[static_cast<size_t>(SpellSlotId::Voice)] = voiceSpell;
  }

  if (tsSpellCheck && instantSpell > 0 &&
      !actor->IsSpellLearned(instantSpell)) {
    spdlog::warn("ActionListener::OnUpdateEquipment {:x} - rejected equipment "
                 "update: spell {:x} is not learned",
                 actorFormId, instantSpell);
    isAllowed = false;
    spellIdsToRemove[static_cast<size_t>(SpellSlotId::Instant)] = instantSpell;
  }

  std::vector<uint32_t> itemIdsToUnequip;

  // THORNSWOOD. One unknown item used to take everything else off with it.
  //
  // Upstream sets isAllowed = false and breaks the moment any worn item is one
  // the server has no record of, so the whole update is thrown away. Measured
  // on the live server on 20 September: 24 refusals across two days, every one
  // of them the same item, 0x13790 IronWarAxe, on every character within
  // seconds of spawning. Skyrim Unbound is in the load order and hands out
  // starting gear inside the client's own game; the server never sees that
  // happen, so the first equipment update a new character sends names an item
  // the server does not have and is refused, and so is every one after it.
  //
  // What that costs is not one axe. The server's equipment record stays empty
  // for the whole session, and on the next spawn the client's applyEquipment
  // does removeAllItems, unequipAll, removeAllItems and then sets the pack to
  // the worn set it was given, which is nothing. So the pack is emptied and
  // refilled four times in a second and a half and ends up bare. That is the
  // 'everything flashed into my inventory and none of it is actually there'
  // and the 'I came in with no clothes on', and they are one defect.
  //
  // With the check off, the unknown item is dropped from the update and
  // everything else is kept, so an axe the server cannot account for costs the
  // axe and nothing else. The item is still not granted: it is simply not
  // allowed to veto the rest. Left as a setting defaulting to upstream, the
  // same as the two above, so this is a decision a server makes rather than
  // one this fork makes for everybody.
  const bool tsInventoryCheck =
    !actor->GetParent() || actor->GetParent()->equipmentInventoryCheckEnabled;

  const auto now = partOne.worldState.GetTimerNow();
  // Thornswood #10579. What the staves in hand have streamed so far comes off
  // them before their charge is read out of the pack below.
  for (const size_t hand : { 0, 1 }) {
    WeaponCharge::SpendOnStream(*actor, hand, now);
  }
  // Bound gear is an effect, not a persistent pack entry. The active cast
  // proves the exact form and hand before a held weapon can be reported.
  equipmentInv.entries.erase(std::remove_if(equipmentInv.entries.begin(),
    equipmentInv.entries.end(), [&](const auto& entry) {
      if (actor->MatchesBoundWeapon(entry, now)) {
        return true;
      }
      // The spell owns Skyrim's nonpersistent bound arrows, too.
      return entry.baseId == kBoundArrow;
    }), equipmentInv.entries.end());

  const auto& inventory = actor->GetInventory();
  std::unordered_set<uint32_t> unknownItemIds;
  for (auto& entry : equipmentInv.entries) {
    if (!inventory.HasItem(entry.baseId)) {
      if (tsInventoryCheck) {
        spdlog::warn(
          "ActionListener::OnUpdateEquipment {:x} - rejected equipment "
          "update: inventory does not contain item {:x}",
          actorFormId, entry.baseId);
        isAllowed = false;
        break;
      }
      unknownItemIds.insert(entry.baseId);
    }
  }

  if (!tsInventoryCheck && !unknownItemIds.empty()) {
    // Whole entries, not AddItem(baseId, count). An entry carries the worn
    // flag and that flag IS the equipment update, so rebuilding one from its
    // base id and count would hand back a pack where nothing is worn, which is
    // the same empty result by a longer road.
    Inventory kept;
    for (const auto& entry : equipmentInv.entries) {
      if (unknownItemIds.count(entry.baseId) == 0) {
        kept.entries.push_back(entry);
      }
    }
    std::stringstream dropped;
    bool firstDropped = true;
    for (uint32_t id : unknownItemIds) {
      if (!firstDropped) {
        dropped << ", ";
      }
      firstDropped = false;
      dropped << std::hex << id;
    }
    spdlog::info("ActionListener::OnUpdateEquipment {:x} - kept the equipment "
                 "update and dropped {} item(s) the server has no record of: {}",
                 actorFormId, unknownItemIds.size(), dropped.str());
    equipmentInv = kept;
  }

  // THORNSWOOD PATCH (Thornswood #4707). The record keeps the names the
  // server gave, never one typed at the enchanting table: Thornswood reads a
  // piece's condition and make off its name (Equipment::TakeNamesFromPack).
  const bool namesTaken =
    isAllowed && data.TakeNamesFromPack(inventory, actor->GetEquipment().inv);
  if (namesTaken) {
    spdlog::info("ActionListener::OnUpdateEquipment {:x} - named what the "
                 "game reported as the pack names it",
                 actorFormId);
  }

  if (isAllowed && data.TakeMagicFromPack(inventory)) {
    spdlog::warn("ActionListener::OnUpdateEquipment {:x} - the game reported "
                 "an enchantment or a poison the pack does not have on that "
                 "piece, so it is left out",
                 actorFormId);
  }
  const auto otherCharge = isAllowed ? data.TakeChargeFromPack(inventory)
                                     : std::vector<Inventory::Worn>();

  // THORNSWOOD. The gear strip.
  //
  // This ORs together the biped slot flags of everything worn and refuses the
  // whole update the moment two items share a single bit, then sends an
  // UnequipItem for EVERY item involved. Vanilla Skyrim already uses slots 44
  // to 47, and cloak, scarf and backpack mods all reach for the same handful
  // of free-looking ones, so on a modded load order this fires constantly and
  // reads as "looting armour takes off what I am wearing and will not let me
  // put it back on".
  //
  // It is an anti-cheat against wearing five chest pieces. On a server that
  // wants its armour mods to work it costs more than it earns.
  if (isAllowed && actor->GetParent() &&
      !actor->GetParent()->equipmentSlotCheckEnabled) {
    // gate off, nothing to check
  } else if (isAllowed) {
    auto worldState = actor->GetParent();
    if (worldState) {
      uint32_t occupiedSlots = 0;
      // Track which item owns each bit so we can report conflicts
      std::array<uint32_t, 32> slotOwner = {};
      for (auto& entry : equipmentInv.entries) {
        if (entry.GetWorn() == Inventory::Worn::None) {
          continue;
        }
        auto lookupRes =
          worldState->GetEspm().GetBrowser().LookupById(entry.baseId);
        if (!lookupRes.rec || lookupRes.rec->GetType() != espm::ARMO::kType) {
          continue;
        }
        auto armoData = espm::GetData<espm::ARMO>(entry.baseId, worldState);
        uint32_t bodyPartFlags = 0;
        if (armoData.bod2.present) {
          bodyPartFlags = armoData.bod2.bodyPartFlags;
        } else if (armoData.bodt.present) {
          bodyPartFlags = armoData.bodt.bodyPartFlags;
        }
        if (bodyPartFlags == 0) {
          continue;
        }
        uint32_t overlap = occupiedSlots & bodyPartFlags;
        if (overlap) {
          // Collect all conflicting item IDs from slotOwner
          std::unordered_set<uint32_t> conflictingItems;
          conflictingItems.insert(entry.baseId);
          for (int bit = 0; bit < 32; ++bit) {
            if (overlap & (1u << bit)) {
              conflictingItems.insert(slotOwner[bit]);
            }
          }
          std::string conflictList;
          for (uint32_t id : conflictingItems) {
            if (!conflictList.empty()) {
              conflictList += ", ";
            }
            conflictList += fmt::format("{:x}", id);
          }
          std::string binaryStr(32, '0');
          for (int bit = 31; bit >= 0; --bit) {
            if (overlap & (1u << (31 - bit))) {
              binaryStr[bit] = '1';
            }
          }
          spdlog::warn(
            "ActionListener::OnUpdateEquipment {:x} - rejected equipment "
            "update: items [{}] share armor slot flags {:x} (0b{})",
            actorFormId, conflictList, overlap, binaryStr);
          isAllowed = false;
          for (uint32_t id : conflictingItems) {
            itemIdsToUnequip.push_back(id);
          }
          break;
        }
        for (int bit = 0; bit < 32; ++bit) {
          if (bodyPartFlags & (1u << bit)) {
            slotOwner[bit] = entry.baseId;
          }
        }
        occupiedSlots |= bodyPartFlags;
      }
    }
  }

  // THORNSWOOD #2262. The gamemode's say over single items. Each item this
  // update puts on that the server's record does not already have on is
  // asked about once, as onEquipItemAttempt, before anything is stored. A
  // refused item is kept in the record as in the pack, not worn, and the rest
  // of the update goes through; the owner's game is told to take it off and
  // keeps it. A login is the same path: the first update after spawning names
  // what the game put back on, and the server's record of a refused item says
  // not worn. Off unless the server setting equipItemAttemptEnabled is on.
  std::vector<uint32_t> refusedItemIds;
  std::vector<uint32_t> refusedLeftWeaponIds;
  if (isAllowed && actor->GetParent() &&
      actor->GetParent()->equipItemAttemptEnabled) {
    std::unordered_set<uint32_t> alreadyWornIds;
    for (const auto& entry : actor->GetEquipment().inv.entries) {
      if (entry.GetWorn() != Inventory::Worn::None) {
        alreadyWornIds.insert(entry.baseId);
      }
    }
    std::unordered_set<uint32_t> asked;
    std::unordered_set<uint32_t> refused;
    for (const auto& entry : equipmentInv.entries) {
      if (entry.GetWorn() == Inventory::Worn::None ||
          alreadyWornIds.count(entry.baseId) ||
          !asked.insert(entry.baseId).second) {
        continue;
      }
      EquipItemAttemptEvent equipItemAttemptEvent(actor, entry.baseId);
      if (!equipItemAttemptEvent.Fire(actor->GetParent())) {
        refused.insert(entry.baseId);
        refusedItemIds.push_back(entry.baseId);
      }
    }
    if (!refused.empty()) {
      for (auto& entry : equipmentInv.entries) {
        if (refused.count(entry.baseId)) {
          entry.SetWorn(Inventory::Worn::None);
        }
      }
      for (uint32_t id : refusedItemIds) {
        spdlog::info("ActionListener::OnUpdateEquipment {:x} - the gamemode "
                     "refused item {:x}; kept the rest of the update",
                     actorFormId, id);
      }
    }
  }

  if (isAllowed && actor->GetParent() && HeavyArmourSwimming::IsDeepWaterForUntrained(
        *actor, actor->GetCellOrWorld().ToFormId(actor->GetParent()->espmFiles), actor->GetPos())) {
    const auto refused = HeavyArmourSwimming::UnwearHeavyArmour(*actor->GetParent(), equipmentInv);
    refusedItemIds.insert(refusedItemIds.end(), refused.begin(), refused.end());
    if (!refused.empty()) HeavyArmourSwimming::Notify(*actor);
  }

  // Both weapon slots, not two distinct base ids: identical daggers may be
  // equipped in opposite hands. Shields and spell hands are independent.
  if (isAllowed && actor->GetParent() && actor->GetParent()->HasEspm() &&
      !actor->HasSkillUnlock("dual")) {
    const auto isWeapon = [&](const auto& entry) {
      if (entry.GetWorn() == Inventory::Worn::None) return false;
      const auto world = actor->GetParent();
      const auto weapon = espm::Convert<espm::WEAP>(
        world->GetEspm().GetBrowser().LookupById(entry.baseId).rec);
      if (!weapon) return false;
      const auto dnam = weapon->GetData(world->GetEspmCache()).weapDNAM;
      if (!dnam) return false;
      return dnam->animType >= espm::WEAP::AnimType::OneHandSword &&
        dnam->animType <= espm::WEAP::AnimType::OneHandMace;
    };
    const bool right = std::any_of(equipmentInv.entries.begin(), equipmentInv.entries.end(),
      [&](const auto& e) { return e.GetWorn() == Inventory::Worn::Right && isWeapon(e); });
    const bool left = std::any_of(equipmentInv.entries.begin(), equipmentInv.entries.end(),
      [&](const auto& e) { return e.GetWorn() == Inventory::Worn::Left && isWeapon(e); });
    if (right && left) {
      for (auto& entry : equipmentInv.entries) {
        if (entry.GetWorn() != Inventory::Worn::Left || !isWeapon(entry)) continue;
        refusedLeftWeaponIds.push_back(entry.baseId);
        entry.SetWorn(Inventory::Worn::None);
      }
    }
  }

  if (isAllowed) {
    actor->ReadBoundWeaponEquipment(msg.data.inv, now);
    // THORNSWOOD #6746. The change number is the record's own, like every
    // other change the server makes to an outfit (ReplaceEquipment,
    // EquipBestWeapon, DropWornPiecesThePackLacks): this one is the next.
    // The game's own number counts from 1 again at every start and never
    // sees the server's changes, so storing it handed two different outfits
    // the same number (main, 29 Nov: server change 2 at the join, then the
    // game's change 2 with a piece more). A view puts on an outfit only when
    // its number differs from the one it holds, so a viewer kept the old
    // outfit until the next change, or for good when that was the last.
    data.numChanges = actor->GetEquipment().numChanges + 1;
    // The neighbours get what was stored, not the client's bytes: the
    // record's number, no refused item in hand, and no name the pack does
    // not give it (#4707).
    UpdateEquipmentMessage stored;
    stored.idx = msg.idx;
    stored.data = data;
    SendToNeighbours(msg.idx, rawMsgData.userId, stored, true);
    actor->SetEquipment(data);
    for (const size_t hand : { 0, 1 }) {
      WeaponCharge::EndStreamOfStaffPutAway(*actor, hand, now);
    }
    for (const auto worn : otherCharge) {
      WeaponCharge::Tell(*actor, worn == Inventory::Worn::Left ? 0 : 1);
    }
    for (uint32_t itemId : refusedLeftWeaponIds) {
      SpSnippetObjectArgument itemArg;
      itemArg.formId = itemId;
      itemArg.type = "Form";
      std::vector<std::optional<std::variant<bool, double, std::string, SpSnippetObjectArgument>>> args;
      args.push_back(itemArg);
      args.push_back(2.0);
      args.push_back(false);
      SpSnippet("Actor", "UnequipItemEx", args, actor->GetFormId())
        .Execute(actor, SpSnippetMode::kNoReturnResult);
    }
    for (uint32_t itemId : refusedItemIds) {
      SpSnippetObjectArgument itemArg;
      itemArg.formId = itemId;
      itemArg.type = "Form";
      std::vector<std::optional<
        std::variant<bool, double, std::string, SpSnippetObjectArgument>>>
        args;
      args.push_back(itemArg);
      args.push_back(false);
      args.push_back(true);
      SpSnippet("Actor", "UnequipItem", args, actor->GetFormId())
        .Execute(actor, SpSnippetMode::kNoReturnResult);
    }
  } else {
    actor->SendInventoryUpdate();

    for (uint32_t spellId : spellIdsToRemove) {
      if (spellId == 0) {
        continue;
      }
      SpSnippetObjectArgument spellArg;
      spellArg.formId = spellId;
      spellArg.type = "Spell";
      std::vector<std::optional<
        std::variant<bool, double, std::string, SpSnippetObjectArgument>>>
        args;
      args.push_back(spellArg);
      SpSnippet("Actor", "RemoveSpell", args, actor->GetFormId())
        .Execute(actor, SpSnippetMode::kNoReturnResult);
    }

    // Calculate diff between current (server) equipment and new (rejected)
    // equipment. Items worn in the new set but not in the current set need
    // to be unequipped on the client to revert the unauthorized change.
    {
      const auto& currentEquip = actor->GetEquipment().inv;

      std::unordered_set<uint32_t> currentWornIds;
      for (const auto& entry : currentEquip.entries) {
        if (entry.GetWorn() != Inventory::Worn::None) {
          currentWornIds.insert(entry.baseId);
        }
      }

      for (const auto& entry : equipmentInv.entries) {
        if (entry.GetWorn() != Inventory::Worn::None &&
            currentWornIds.find(entry.baseId) == currentWornIds.end()) {
          spdlog::info(
            "ActionListener::OnUpdateEquipment {:x} - unequipping item {:x} "
            "(not in current equipment, unauthorized change)",
            actorFormId, entry.baseId);
          itemIdsToUnequip.push_back(entry.baseId);
        }
      }

      // TODO: consider doing EquipItem for items worn in current equipment
      // but not worn in the new equipment (client tried to unequip them)
    }

    for (uint32_t itemId : itemIdsToUnequip) {
      SpSnippetObjectArgument itemArg;
      itemArg.formId = itemId;
      itemArg.type = "Form";
      std::vector<std::optional<
        std::variant<bool, double, std::string, SpSnippetObjectArgument>>>
        args;
      args.push_back(itemArg);
      args.push_back(false);
      args.push_back(true);
      SpSnippet("Actor", "UnequipItem", args, actor->GetFormId())
        .Execute(actor, SpSnippetMode::kNoReturnResult);
    }
  }

  UpdateEquipmentAttemptEvent updateEquipmentAttemptEvent(actor, data,
                                                          isAllowed);
  updateEquipmentAttemptEvent.Fire(actor->GetParent());
}

void ActionListener::OnActivate(const RawMessageData& rawMsgData,
                                const ActivateMessage& msg)
{
  if (!partOne.HasEspm())
    throw std::runtime_error("No loaded esm or esp files are found");

  const auto ac = partOne.serverState.ActorByUser(rawMsgData.userId);
  if (!ac)
    throw std::runtime_error("Can't do this without Actor attached");

  if (msg.data.caster != 0x14) {
    auto form = partOne.worldState.LookupFormByIdNoLoad(
      static_cast<uint32_t>(msg.data.caster));
    if (form && form->AsActor() && form->AsActor()->IsServerControlled()) {
      partOne.SendHostStop(rawMsgData.userId, *form->AsActor());
      return;
    }
  }

  auto it =
    partOne.worldState.hosters.find(static_cast<uint32_t>(msg.data.caster));
  auto hosterId = it == partOne.worldState.hosters.end() ? 0 : it->second;

  if (msg.data.caster != 0x14) {
    if (hosterId != ac->GetFormId()) {
      std::stringstream ss;
      ss << std::hex << "Bad hoster is attached to caster 0x"
         << msg.data.caster << ", expected 0x" << ac->GetFormId()
         << ", but found 0x" << hosterId;
      throw std::runtime_error(ss.str());
    }
  }

  auto targetPtr = std::dynamic_pointer_cast<MpObjectReference>(
    partOne.worldState.LookupFormById(static_cast<uint32_t>(msg.data.target)));
  if (!targetPtr)
    return;

  // THORNSWOOD (Thornswood #8771). The game gives nobody a static to press.
  // Only a script or an activate parent on the server activates one: the
  // marker that holds a puzzle, for its four buttons.
  if (const auto& type = targetPtr->GetBaseType();
      type == "STAT" || type == "MSTT") {
    throw std::runtime_error("Nobody can press a static");
  }

  if (msg.data.caster == 0x14 && !msg.data.isSecondActivation &&
      !msg.data.robbery.value_or(false)) {
    if (auto* horse = targetPtr->AsActor(); horse && partOne.mounts.EnabledHorse(*horse)) {
      partOne.mounts.Begin(partOne, *ac, *horse);
      return;
    }
  }
  // Thornswood #10550. Whoever opens, takes or uses something is seen.
  if (msg.data.caster == 0x14) {
    ac->EndSpellHold(SpellHolds::Kind::Invisible);
  }
  // Ordinary activation and deliberate robbery are distinct actions.
  // Absent preserves the older client's activation protocol. A requested
  // robbery can only come from the connected person's own character and
  // target another player; Activate still enforces the full theft policy.
  const auto* mark = targetPtr->AsActor();
  const bool playerTarget = mark && mark->IsCreatedAsPlayer();
  if (msg.data.robbery.has_value()) {
    if (msg.data.robbery.value() &&
        (msg.data.caster != 0x14 || !playerTarget)) {
      return;
    }
    if (!msg.data.robbery.value() && playerTarget) {
      return;
    }
  }

  // THORNSWOOD (Thornswood #9062). The lock first, when the person's game
  // says it opened there, so the press below finds it open if it may. A
  // refusal is told by the OpenLock message the game sent for the same
  // opening, and by the press when the lock refuses it.
  if (msg.data.caster == 0x14 && msg.data.openedLock.value_or(false)) {
    constexpr bool kTellRefused = false;
    targetPtr->OpenLock(*ac, kTellRefused);
  }

  constexpr bool kDefaultProcessingOnlyFalse = false;
  targetPtr->Activate(
    msg.data.caster == 0x14 ? *ac
                            : partOne.worldState.GetFormAt<MpObjectReference>(
                                static_cast<uint32_t>(msg.data.caster)),
    kDefaultProcessingOnlyFalse, msg.data.isSecondActivation);
  if (hosterId) {
    auto actor =
      std::dynamic_pointer_cast<MpActor>(partOne.worldState.LookupFormById(
        static_cast<uint32_t>(msg.data.caster)));
    if (actor) {
      actor->EquipBestWeapon();
    }
  }
}

namespace {
// THORNSWOOD PATCH (Thornswood #8348, #8300, #4916). The client moves an item
// on its own screen first and asks after (containersService.ts, the drop
// service). A put, take or drop the server does not make, whoever refuses
// it, is answered with the mover's pack as the server has it, so the item is
// back where it was: the gamemode's onPutItem, onTakeItem or onDropItem
// (move returns false), or the engine itself (SweetCantDrop, a target that
// is not there, a mover who does not occupy the container, a pickpocket who
// can no longer pickpocket or takes a worn piece, gold, the drop limits, a
// count the giver does not hold, a stack past its limit). A move that goes
// through sends the pack already (MpObjectReference::RemoveItems). Every
// client move passes through here, so this is the one place that answers
// one; an engine refusal still throws on, so it is logged as before.
template <class Move>
void AnswerMove(MpActor& mover, Move&& move)
{
  bool moved = false;
  try {
    moved = move();
  } catch (...) {
    mover.SendInventoryUpdate();
    throw;
  }
  if (!moved) {
    mover.SendInventoryUpdate();
  }
}
}

void ActionListener::OnPutItem(const RawMessageData& rawMsgData,
                               const PutItemMessage& msg)
{
  MpActor* actor = partOne.serverState.ActorByUser(rawMsgData.userId);
  if (!actor) {
    return;
  }

  AnswerMove(*actor, [&] {
    auto& ref = partOne.worldState.GetFormAt<MpObjectReference>(msg.target);

    auto worldState = actor->GetParent();
    if (!worldState) {
      spdlog::error("No WorldState attached");
      return false;
    }

    if (worldState->HasKeyword(msg.baseId, "SweetCantDrop")) {
      spdlog::error("Attempt to put SweetCantDrop item {:x}",
                    actor->GetFormId());
      return false;
    }

    Inventory::Entry entry;
    entry.baseId = msg.baseId;
    entry.count = msg.count;
    static_cast<Inventory::ExtraData&>(entry) =
      static_cast<const Inventory::ExtraData&>(msg);
    entry.SetWorn(Inventory::Worn::None);
    // Thornswood #9080: the stack the client means, by the owner it holds.
    entry = actor->GetInventory().MatchClientStack(entry);

    return ref.PutItem(*actor, entry);
  });
}

void ActionListener::OnTakeItem(const RawMessageData& rawMsgData,
                                const TakeItemMessage& msg)
{
  MpActor* actor = partOne.serverState.ActorByUser(rawMsgData.userId);
  if (!actor) {
    return;
  }

  AnswerMove(*actor, [&] {
    auto& ref = partOne.worldState.GetFormAt<MpObjectReference>(msg.target);

    auto worldState = actor->GetParent();
    if (!worldState) {
      spdlog::error("No WorldState attached");
      return false;
    }

    if (worldState->HasKeyword(msg.baseId, "SweetCantDrop")) {
      spdlog::error("Attempt to take SweetCantDrop item {:x}",
                    actor->GetFormId());
      return false;
    }

    Inventory::Entry entry;
    entry.baseId = msg.baseId;
    entry.count = msg.count;
    static_cast<Inventory::ExtraData&>(entry) =
      static_cast<const Inventory::ExtraData&>(msg);
    // Thornswood #9080: the stack the client means, by the owner it holds.
    entry = ref.GetInventory().MatchClientStack(entry);

    return ref.TakeItem(*actor, entry);
  });
}

namespace {
void DropInventoryItem(PartOne& partOne, const RawMessageData& rawMsgData,
                       uint64_t base, uint32_t count,
                       const std::optional<std::string>& name)
{
  const uint32_t baseId = FormIdCasts::LongToNormal(base);
  MpActor* ac = partOne.serverState.ActorByUser(rawMsgData.userId);
  if (!ac) {
    return spdlog::error("Unable to drop an item from user with id: {}.",
                         rawMsgData.userId);
  }

  AnswerMove(*ac, [&] {
    auto worldState = ac->GetParent();
    if (!worldState) {
      spdlog::error("No WorldState attached");
      return false;
    }

    if (worldState->HasKeyword(baseId, "SweetCantDrop")) {
      spdlog::error("Attempt to drop SweetCantDrop item {:x}",
                    ac->GetFormId());
      return false;
    }

    const auto entry = ac->GetInventory().ResolveDrop(baseId, count, name);
    if (!entry) {
      return false;
    }

    // THORNSWOOD (Thornswood #8404). A drop that takes an item with its own
    // reference along with a plain stack puts each down as what it is: the
    // item as its reference, the rest as before.
    bool moved = true;
    for (const auto& piece :
         ac->GetInventory().ResolveReferences({ *entry })) {
      moved = ac->DropItem(baseId, piece) && moved;
    }
    return moved;
  });
}
}

void ActionListener::OnDropItem(const RawMessageData& rawMsgData,
                                const DropItemMessage& msg)
{
  DropInventoryItem(partOne, rawMsgData, msg.baseId, msg.count, std::nullopt);
}

void ActionListener::OnDropNamedItem(const RawMessageData& rawMsgData,
                                     const DropNamedItemMessage& msg)
{
  // An incomplete named request must never fall back to the old choice.
  DropInventoryItem(partOne, rawMsgData, msg.baseId, msg.count,
                    msg.name.value_or(""));
}

void ActionListener::OnPlayerBowShot(const RawMessageData& rawMsgData,
                                     const PlayerBowShotMessage& msg)
{
  MpActor* ac = partOne.serverState.ActorByUser(rawMsgData.userId);
  if (!ac) {
    return spdlog::error("Unable to shot from user with id: {}.",
                         rawMsgData.userId);
  }

  if (!partOne.mounts.CanAttack(*ac)) return;

  auto worldState = ac->GetParent();
  if (!worldState) {
    return;
  }

  auto ammoLookupRes =
    worldState->GetEspm().GetBrowser().LookupById(msg.ammoId);
  if (!ammoLookupRes.rec) {
    return spdlog::error("ActionListener::OnPlayerBowShot {:x} - unable to "
                         "find espm record for {:x}",
                         ac->GetFormId(), msg.ammoId);
  }

  if (ammoLookupRes.rec->GetType().ToString() != "AMMO") {
    return spdlog::error(
      "ActionListener::OnPlayerBowShot {:x} - unable to shot not an ammo {:x}",
      ac->GetFormId(), msg.ammoId);
  }

  ac->NoteShotPower(msg.ammoId, msg.power, std::chrono::steady_clock::now());

  if (msg.ammoId == kBoundArrow) {
    return; // The active bound bow owns that arrow count on the caster.
  }
  ac->RemoveItem(msg.ammoId, 1, nullptr);
  // THORNSWOOD (Thornswood #8993). The arrow is in the air until its game
  // says where it came to rest (OnArrowLanded).
  ac->NoteArrowShot(msg.ammoId);
}

void ActionListener::OnArrowLanded(const RawMessageData& rawMsgData,
                                   const ArrowLandedMessage& msg)
{
  MpActor* ac = partOne.serverState.ActorByUser(rawMsgData.userId);
  if (!ac) {
    return spdlog::error("ActionListener::OnArrowLanded - no actor for user "
                         "{}",
                         rawMsgData.userId);
  }
  const NiPoint3 pos = { msg.pos[0], msg.pos[1], msg.pos[2] };
  const NiPoint3 rot = { msg.rot[0], msg.rot[1], msg.rot[2] };
  ac->PlaceLandedArrow(msg.ammoId, pos, rot);
}

void ActionListener::OnOpenLock(const RawMessageData& rawMsgData,
                                const OpenLockMessage& msg)
{
  MpActor* ac = partOne.serverState.ActorByUser(rawMsgData.userId);
  if (!ac) {
    return spdlog::error("ActionListener::OnOpenLock - no actor for user {}",
                         rawMsgData.userId);
  }
  auto target = std::dynamic_pointer_cast<MpObjectReference>(
    partOne.worldState.LookupFormById(msg.refrId));
  if (!target) {
    return spdlog::warn("ActionListener::OnOpenLock {:x} - no reference "
                        "{:x}",
                        ac->GetFormId(), msg.refrId);
  }
  target->OpenLock(*ac);
}

void ActionListener::OnBreakLockpick(const RawMessageData& rawMsgData,
                                     const BreakLockpickMessage& msg)
{
  MpActor* ac = partOne.serverState.ActorByUser(rawMsgData.userId);
  if (!ac) {
    return spdlog::error(
      "ActionListener::OnBreakLockpick - no actor for user {}",
      rawMsgData.userId);
  }
  auto target = std::dynamic_pointer_cast<MpObjectReference>(
    partOne.worldState.LookupFormById(msg.refrId));
  if (!target) {
    return spdlog::warn("ActionListener::OnBreakLockpick {:x} - no "
                        "reference {:x}",
                        ac->GetFormId(), msg.refrId);
  }
  target->BreakLockpicks(*ac, msg.count);
}

void ActionListener::OnPoisonWeapon(const RawMessageData& rawMsgData,
                                    const PoisonWeaponMessage& msg)
{
  MpActor* ac = partOne.serverState.ActorByUser(rawMsgData.userId);
  if (!ac) {
    return spdlog::error("ActionListener::OnPoisonWeapon - no actor for user "
                         "{}",
                         rawMsgData.userId);
  }
  if (!WeaponMagic::PutPoisonOn(*ac, msg.poisonId, msg.weaponId,
                                msg.isLeft ? 0 : 1)) {
    spdlog::warn("ActionListener::OnPoisonWeapon {:x} - may not put {:x} on "
                 "{:x}, so their game gets its pack back",
                 ac->GetFormId(), msg.poisonId, msg.weaponId);
    ac->SendInventoryUpdate();
    return;
  }
  WeaponPoisonedEvent(ac->GetFormId(), msg.poisonId, msg.weaponId)
    .Fire(&partOne.worldState);
}

void ActionListener::OnRefillWeapon(const RawMessageData& rawMsgData,
                                    const RefillWeaponMessage& msg)
{
  MpActor* ac = partOne.serverState.ActorByUser(rawMsgData.userId);
  if (!ac) {
    return spdlog::error("ActionListener::OnRefillWeapon - no actor for user "
                         "{}",
                         rawMsgData.userId);
  }
  const std::optional<size_t> hand =
    msg.isWorn ? std::optional<size_t>(msg.isLeft ? 0 : 1) : std::nullopt;
  if (hand) {
    WeaponCharge::SpendOnStream(*ac, *hand,
                                partOne.worldState.GetTimerNow());
  }
  if (!WeaponCharge::Refill(*ac, msg.gemId, msg.soul, msg.weaponId,
                            msg.enchantmentId, hand, msg.chargeBefore)) {
    spdlog::warn(
      "ActionListener::OnRefillWeapon {:x} - may not fill {:x} with "
      "{:x}, so their game gets its pack back",
      ac->GetFormId(), msg.weaponId, msg.gemId);
    ac->SendInventoryUpdate();
  }
  if (hand) {
    WeaponCharge::Tell(*ac, *hand);
  }
}

void ActionListener::OnTrapHit(const RawMessageData& rawMsgData,
                               const TrapHitMessage& msg)
{
  MpActor* ac = partOne.serverState.ActorByUser(rawMsgData.userId);
  if (!ac) {
    return spdlog::error("ActionListener::OnTrapHit - no actor for user {}",
                         rawMsgData.userId);
  }
  auto trap = std::dynamic_pointer_cast<MpObjectReference>(
    partOne.worldState.LookupFormById(msg.trapId));
  if (!trap || trap->AsActor()) {
    return spdlog::warn("ActionListener::OnTrapHit {:x} - no trap {:x}",
                        ac->GetFormId(), msg.trapId);
  }
  // A game reports only what touches its own person, and only a trap near
  // them can: one the server does not count them near is refused.
  // (Not named "near": Windows headers make that word a macro.)
  const auto& listeners = trap->GetActorListeners();
  if (std::find(listeners.begin(), listeners.end(), ac) == listeners.end()) {
    return spdlog::warn("ActionListener::OnTrapHit {:x} - trap {:x} is not "
                        "near them",
                        ac->GetFormId(), msg.trapId);
  }
  if (ac->IsDead()) {
    return;
  }

  // The game's TESTrapHitEvent flag (game/Events.h in the platform): 2 when
  // the touch starts, 0 while it goes on, 1 when it ends. The event's speed
  // and place of the touch are not read by the platform yet; the scripts
  // get 0 for them (TrapHitBase passes them on to ProcessTrapHit only, for
  // the push).
  spdlog::info("ActionListener::OnTrapHit {:x} - trap {:x} kind {}",
               ac->GetFormId(), msg.trapId, msg.kind);
  if (msg.kind == 1) {
    VarValue args[1] = { VarValue(ac->ToGameObject()) };
    return trap->SendPapyrusEvent("OnTrapHitStop", args, 1);
  }
  if (msg.kind != 0 && msg.kind != 2) {
    return spdlog::warn("ActionListener::OnTrapHit {:x} - kind {} is not "
                        "a trap hit",
                        ac->GetFormId(), msg.kind);
  }
  const bool start = msg.kind == 2;
  VarValue args[10] = {
    VarValue(ac->ToGameObject()),      // akTarget
    VarValue(0.0),                     // afXVel
    VarValue(0.0),                     // afYVel
    VarValue(0.0),                     // afZVel
    VarValue(0.0),                     // afXPos
    VarValue(0.0),                     // afYPos
    VarValue(0.0),                     // afZPos
    VarValue(static_cast<int32_t>(0)), // aeMaterial
    VarValue(start),                   // abInitialHit
    VarValue(static_cast<int32_t>(0))  // aeMotionType
  };
  trap->SendPapyrusEvent(start ? "OnTrapHitStart" : "OnTrapHit", args, 10);
}

void ActionListener::OnFinishSpSnippet(const RawMessageData& rawMsgData,
                                       const FinishSpSnippetMessage& msg)
{
  MpActor* actor = partOne.serverState.ActorByUser(rawMsgData.userId);
  if (!actor) {
    throw std::runtime_error(
      "Unable to finish SpSnippet: No Actor found for user " +
      std::to_string(rawMsgData.userId));
  }

  actor->ResolveSnippet(
    static_cast<uint32_t>(msg.snippetIdx),
    SpSnippet::VarValueFromSpSnippetReturnValue(msg.returnValue));
}

void ActionListener::OnEquip(const RawMessageData& rawMsgData,
                             const OnEquipMessage& msg)
{
  MpActor* actor = partOne.serverState.ActorByUser(rawMsgData.userId);
  if (!actor) {
    throw std::runtime_error(
      "Unable to finish SpSnippet: No Actor found for user " +
      std::to_string(rawMsgData.userId));
  }

  std::ignore = actor->OnEquip(msg.baseId);
}

void ActionListener::OnConsoleCommand(const RawMessageData& rawMsgData,
                                      const ConsoleCommandMessage& msg)
{
  MpActor* me = partOne.serverState.ActorByUser(rawMsgData.userId);
  if (me) {
    std::vector<ConsoleCommands::Argument> consoleArgs;
    consoleArgs.resize(msg.data.args.size());
    for (size_t i = 0; i < msg.data.args.size(); i++) {
      consoleArgs[i] = ConsoleCommands::Argument(msg.data.args[i]);
    }
    ConsoleCommands::Execute(*me, msg.data.commandName, consoleArgs);
  }
}

void ActionListener::OnCraftItem(const RawMessageData& rawMsgData,
                                 const CraftItemMessage& msg)
{
  craftService->OnCraftItem(rawMsgData, msg.data.craftInputObjects,
                            msg.data.workbench, msg.data.resultObjectId,
                            msg.data.resultPotion, msg.data.resultEnchantment,
                            msg.data.resultMaxCharge);
}

void ActionListener::OnHostAttempt(const RawMessageData& rawMsgData,
                                   const HostMessage& msg)
{
  uint32_t remoteId = FormIdCasts::LongToNormal(msg.remoteId);

  MpActor* me = partOne.serverState.ActorByUser(rawMsgData.userId);
  if (!me) {
    throw std::runtime_error("Unable to host without actor attached");
  }

  auto& remote = partOne.worldState.GetFormAt<MpObjectReference>(remoteId);

  if (remote.AsActor() && remote.AsActor()->IsServerControlled()) {
    partOne.SendHostStop(rawMsgData.userId, remote);
    return;
  }

  auto user = partOne.serverState.UserByActor(remote.AsActor());
  if (user != Networking::InvalidUserId) {
    return;
  }

  // THORNSWOOD (Thornswood #9823). Somebody's character whose owner has left
  // in the middle of a fight stands where it was. Nobody else's game moves it
  // or fights with it.
  if (remote.AsActor() && remote.AsActor()->GetProfileId() >= 0) {
    partOne.SendHostStop(rawMsgData.userId, remote);
    return;
  }

  auto& hoster = partOne.worldState.hosters[remoteId];
  const uint32_t prevHoster = hoster;

  // THORNSWOOD (Thornswood #6247). Who hosts an NPC changes on events, not
  // when its moves go quiet. A hoster keeps it until its session ends
  // (MpActor::HandOffHostedActors) or it can no longer see the NPC
  // (MpObjectReference::Unsubscribe); either tells everybody near the NPC
  // that nobody hosts it, and one of them asks. Until 16 Nov 2026 a hoster
  // lost an NPC whenever 2 s passed without a move for it, which made every
  // game send every NPC's place every 130 ms, still or not, only to keep it.
  if (hoster != 0 && hoster != me->GetFormId() &&
      IsHosting(hoster, remote)) {
    // The asker missed that somebody hosts it: say so, to the asker only.
    remote.SendIsHostedByOther(*me, true);
    return;
  }

  if (hoster != me->GetFormId()) {
    // Which actor, the hoster it had and the one it has now (Thornswood
    // #1270). This said "from {0:x} to {0:x}" and printed the old hoster
    // twice, so every line before the 29 September crashes read "from 0 to
    // 0" and named nobody.
    partOne.GetLogger().info("Hoster of {0:x} changed from {1:x} to {2:x}",
                             remoteId, prevHoster, me->GetFormId());
    if (prevHoster != me->GetFormId()) {
      if (auto actor = remote.AsActor()) {
        actor->AcceptClientHost();
      }
    }
    hoster = me->GetFormId();
    remote.UpdateHoster(hoster);

    auto remoteAsActor = remote.AsActor();
    if (remoteAsActor) {
      // The new hoster counts its moves from 1.
      remoteAsActor->ForgetClientMoves();
      remoteAsActor->EquipBestWeapon();
    }

    uint64_t longFormId = remote.GetFormId();
    if (remoteAsActor && longFormId < 0xff000000) {
      longFormId += 0x100000000;
    }

    if (remoteAsActor) {
      // The client needs the NPC's current values even if it has not been hit.
      auto* part = &partOne;
      const auto runtime = remoteAsActor->GetRuntimeIdentity();
      const auto hosterId = me->GetFormId();
      const auto userId = rawMsgData.userId;
      partOne.worldState.SetTimer(std::chrono::seconds(1))
        .Then([part, remoteId, runtime, hosterId, userId](Viet::Void) {
          auto& world = part->worldState;
          const auto hosted = world.hosters.find(remoteId);
          if (hosted == world.hosters.end() || hosted->second != hosterId) {
            return;
          }
          const auto form = world.LookupFormByIdNoLoad(remoteId);
          auto* actor = form ? form->AsActor() : nullptr;
          auto* owner = part->serverState.ActorByUser(userId);
          if (!actor || !runtime || actor->GetRuntimeIdentity() != runtime ||
              !owner || owner->GetFormId() != hosterId) {
            return;
          }

          const auto& values = actor->GetActorValues();
          ChangeValuesMessage message;
          message.idx = actor->GetIdx();
          message.data.health = values.healthPercentage;
          message.data.magicka = values.magickaPercentage;
          message.data.stamina = values.staminaPercentage;
          owner->SendToUser(message, true);
        });
    }

    HostStartMessage message;
    message.target = longFormId;
    partOne.GetSendTarget().Send(rawMsgData.userId, message, true);

    auto& prevHosterForm = partOne.worldState.LookupFormById(prevHoster);
    if (MpActor* prevHosterActor =
          prevHosterForm ? prevHosterForm->AsActor() : nullptr) {
      auto prevHosterUser = partOne.serverState.UserByActor(prevHosterActor);
      if (prevHosterUser != Networking::InvalidUserId &&
          prevHosterUser != rawMsgData.userId) {
        HostStopMessage message;
        message.target = longFormId;
        partOne.GetSendTarget().Send(prevHosterUser, message, true);
      }
    }
  }
}

bool ActionListener::IsHosting(uint32_t hosterId,
                               MpObjectReference& remote)
{
  auto& form = partOne.worldState.LookupFormByIdNoLoad(hosterId);
  auto hosterActor = form ? form->AsActor() : nullptr;
  if (!hosterActor ||
      partOne.serverState.UserByActor(hosterActor) ==
        Networking::InvalidUserId) {
    return false;
  }
  const auto& listeners = remote.GetActorListeners();
  return std::find(listeners.begin(), listeners.end(), hosterActor) !=
    listeners.end();
}

void ActionListener::OnCustomEvent(const RawMessageData& rawMsgData,
                                   const CustomEventMessage& msg)
{
  auto ac = partOne.serverState.ActorByUser(rawMsgData.userId);
  if (!ac) {
    return;
  }
  if (msg.eventName.empty() || msg.eventName[0] != '_') {
    return;
  }

  nlohmann::json jsonArray = nlohmann::json::array();

  for (auto& arg : msg.argsJsonDumps) {
    jsonArray.push_back(nlohmann::json::parse(arg));
  }

  const std::string jsonArrayDump = jsonArray.dump();

  for (auto& listener : partOne.GetListeners()) {
    CustomEvent customEvent(ac->GetFormId(), msg.eventName, jsonArrayDump);
    listener->OnMpApiEvent(customEvent);
  }
}

void ActionListener::OnFallLanding(const RawMessageData& rawMsgData,
                                   const FallLandingMessage& msg)
{
  auto* actor = partOne.serverState.ActorByUser(rawMsgData.userId);
  if (actor && actor->GetIdx() == msg.idx) {
    actor->ReportFall(msg.seq, msg.teleportSeq,
                      FallReports::Landing{ msg.before, msg.maximum }, {});
  }
}

void ActionListener::OnFallHealth(const RawMessageData& rawMsgData,
                                  const FallHealthMessage& msg)
{
  auto* actor = partOne.serverState.ActorByUser(rawMsgData.userId);
  if (actor && actor->GetIdx() == msg.idx) {
    actor->ReportFall(msg.seq, msg.teleportSeq, {}, msg.after);
  }
}

void ActionListener::OnFallResync(const RawMessageData& rawMsgData,
                                  const FallResyncMessage& msg)
{
  auto* actor = partOne.serverState.ActorByUser(rawMsgData.userId);
  if (actor && actor->GetIdx() == msg.idx) {
    actor->ResyncFallHealth(msg.teleportSeq);
  }
}

void ActionListener::OnAfterFallValues(const RawMessageData& rawMsgData,
                                       const AfterFallValuesMessage& msg)
{
  auto* actor = partOne.serverState.ActorByUser(rawMsgData.userId);
  if (!actor || actor->GetIdx() != msg.idx) return;
  const auto follow = actor->TakeFallFollowUp(msg.seq);
  if (follow == FallReports::FollowUp::Stale) return;
  auto data = msg.data;
  if (follow == FallReports::FollowUp::ResourcesOnly || !data.health ||
      !(*data.health >= 0.f && *data.health < actor->GetActorValues().healthPercentage)) {
    data.health.reset();
  }
  ApplyValues(actor, data, data.health.has_value());
}

void ActionListener::OnChangeValues(const RawMessageData& rawMsgData,
                                    const ChangeValuesMessage& msg)
{
  MpActor* actor = partOne.serverState.ActorByUser(rawMsgData.userId);
  if (!actor) {
    return spdlog::error(
      "ActionListener::OnChangeValues - no Actor attached to userId {}",
      rawMsgData.userId);
  }

  if (msg.idx && *msg.idx != actor->GetIdx()) {
    return;
  }

  ApplyValues(actor, msg.data, false);
}

void ActionListener::ApplyValues(MpActor* actor,
                                 const ChangeValuesMessage::Data& data,
                                 bool freshLoss)
{
  const auto now = std::chrono::steady_clock::now();
  const float timeAfterRegeneration = CropPeriodAfterLastRegen(
    actor->GetDurationOfAttributesPercentagesUpdate(now).count());

  const auto& currentValues = actor->GetActorValues();

  ChangeValuesMessage outMsg;
  outMsg.idx = actor->GetIdx();
  bool sendOutMsg = false;

  // A resource restored by the server can be stale in this snapshot.
  // Do not discard another value or pay for healing with stale magicka.
  const auto fresh = [&](espm::ActorValue av, std::optional<float> sample) {
    if (sample && actor->ShouldSkipRestoration(av)) {
      sample.reset();
    }
    return sample;
  };
  const auto magicka = fresh(espm::ActorValue::Magicka, data.magicka);
  auto process = [&](espm::ActorValue av, std::optional<float> inputVal,
                     float currentVal, std::optional<float>& outVal) {
    if (!inputVal || !std::isfinite(*inputVal)) {
      return;
    }

    const bool unchanged = MathUtils::IsNearlyEqual(currentVal, *inputVal);
    if (unchanged && av != espm::ActorValue::Health) {
      return;
    }

    float newVal = *inputVal;

    if (av == espm::ActorValue::Health) {
      newVal = CropHealthRegeneration(newVal, timeAfterRegeneration, actor);
      newVal = actor->ReconcileSelfHealing(*inputVal, newVal, magicka,
                                          partOne.worldState.GetTimerNow());
    } else if (av == espm::ActorValue::Magicka) {
      newVal = CropMagickaRegeneration(newVal, timeAfterRegeneration, actor);
    }

    if (unchanged) {
      actor->ConfirmOwnerHealth();
      return;
    }

    if (!MathUtils::IsNearlyEqual(newVal, *inputVal)) {
      outVal = newVal;
      sendOutMsg = true;
    }

    // Thornswood #8550, #9553. Health a person's own game took away, which
    // the server dealt no blow or spell for: a fall, or what that game drew
    // landing on them (another's spell stream). Said so each such loss can be
    // told from the server's own "weapon hit" and spell lines.
    if (av == espm::ActorValue::Health && newVal < currentVal &&
        !MathUtils::IsNearlyEqual(newVal, currentVal)) {
      spdlog::info("health from {:x}'s own game: {:.1f}% -> {:.1f}%",
                   actor->GetFormId(), currentVal * 100.f, newVal * 100.f);
    }

    actor->SetPercentage(av, newVal);
  };

  process(espm::ActorValue::Health,
          freshLoss ? data.health : fresh(espm::ActorValue::Health, data.health),
          currentValues.healthPercentage, outMsg.data.health);
  process(espm::ActorValue::Magicka, magicka,
          currentValues.magickaPercentage, outMsg.data.magicka);
  process(espm::ActorValue::Stamina,
          fresh(espm::ActorValue::Stamina, data.stamina),
          currentValues.staminaPercentage, outMsg.data.stamina);

  if (sendOutMsg) {
    actor->SendToUser(outMsg, true);
  }
}

namespace {

bool IsUnarmedAttack(const uint32_t sourceFormId)
{
  return sourceFormId == 0x1f4;
}

float CalculateCurrentHealthPercentage(MpActor& actor, float damage,
                                       float healthPercentage,
                                       float* outBaseHealth)
{
  // THORNSWOOD PATCH (Thornswood #8408). The hit takes its share of the
  // actor's maximum health, Fortify Health and Ravage Health included
  // (MpActor::GetMaximumValues), not of the record's base alone.
  const float baseHealth = actor.GetMaximumValues().health;

  if (outBaseHealth) {
    *outBaseHealth = baseHealth;
  }

  const float damagePercentage = damage / baseHealth;
  const float currentHealthPercentage = healthPercentage - damagePercentage;

  /// TODO add check for nan and inf!
  return currentHealthPercentage <= 0.f ? 0.f : currentHealthPercentage;
}

// THORNSWOOD (Thornswood #10527, #10530). What the hit takes once the
// gamemode has been asked (BlowEvent.h). A hit that comes to nothing and that
// no block stopped anything of is not asked about.
float AskOnBlow(WorldState& worldState, MpActor& target,
                const MpActor& aggressor, uint32_t source,
                const BlowDamage& blow, const BlowEvent::Kind& kind)
{
  if (blow.landed <= 0.f && blow.stopped <= 0.f) {
    return blow.landed;
  }
  const float health = target.GetChangeForm().actorValues.healthPercentage *
    target.GetMaximumValues().health;
  BlowEvent event(target, aggressor, source, blow.landed, blow.stopped, health,
                  kind);
  event.Fire(&worldState);
  return event.GetDamage();
}

// THORNSWOOD (Thornswood #9063, upstream skymp #491). How far a blow
// reaches, as the game works it out (Actor::GetReach): a bash
// fCombatBashReach, a blow with no weapon the race's unarmed reach, any
// other the weapon's reach times fCombatDistance; each times how big the
// striker is (ActorCombatValues::Scale: the reference's scale, the race's
// height and the record's). The scale was the "missing reach component"
// upstream patched with 15 units on a hit's distance to the target's bounds,
// a check no hit ran any more.
float GetReach(const MpActor& actor, const HitData& hitData)
{
  auto espmProvider = actor.GetParent();
  float reach = 0.f;
  if (hitData.isBashAttack) {
    reach = espmProvider->GetGameSetting("fCombatBashReach", 141.f);
  } else if (IsUnarmedAttack(hitData.source)) {
    reach =
      espm::GetData<espm::RACE>(actor.GetRaceId(), espmProvider).unarmedReach;
  } else {
    auto weapDNAM =
      espm::GetData<espm::WEAP>(hitData.source, espmProvider).weapDNAM;
    reach = (weapDNAM ? weapDNAM->reach : 0.f) *
      espmProvider->GetGameSetting("fCombatDistance", 141.f);
  }
  return reach * ActorCombatValues::Scale(actor);
}

// THORNSWOOD (Thornswood #8582). The damage a weapon hit does to a
// destructible object, as the game deals it: the weapon's own damage, and a
// shot's arrow or bolt's on top.
float DestructionDamageOfHit(MpActor& aggressor, const HitData& hitData,
                             WorldState* worldState)
{
  auto& browser = worldState->GetEspm().GetBrowser();
  float damage = 0.f;
  const auto weapon = espm::Convert<espm::WEAP>(
    browser.LookupById(hitData.source).rec);
  if (weapon) {
    const auto data = weapon->GetData(worldState->GetEspmCache());
    if (data.weapData) {
      damage += static_cast<float>(data.weapData->damage);
    }
  }
  const auto ammoLookup = ActorCombatValues::ShotAmmo(aggressor, hitData);
  if (const auto ammo = espm::Convert<espm::AMMO>(ammoLookup.rec)) {
    const float ammoDamage = ammo->GetData(worldState->GetEspmCache()).damage;
    if (std::isfinite(ammoDamage)) {
      damage += ammoDamage;
    }
  }
  return damage > 0.f ? damage : 0.f;
}

// THORNSWOOD PATCH (Thornswood #9823). Dual wield's points: how many times
// faster the actor swings while each hand holds a weapon (HitMods.h).
float DualWieldSpeed(const MpActor& actor)
{
  const auto held = actor.GetEquippedWeapon();
  return held[0] && held[1]
    ? std::max(1.f, HitMods::Of(actor, HitMods::kDualWieldSpeedMult, 1.f))
    : 1.f;
}

// The least time between two blows of one hand with the hit's weapon.
float SecondsBetweenBlows(const MpActor& actor, const HitData& hitData)
{
  const auto weapon =
    espm::GetData<espm::WEAP>(hitData.source, actor.GetParent()).weapDNAM;
  if (!weapon) {
    throw std::runtime_error(fmt::format(
      "Cannot get weapon speed from source: {0:x}", hitData.source));
  }
  const float swing = 1.1f / weapon->speed;
  return swing * (weapon->speed <= 0.75f ? 0.55f : 0.7f) /
    DualWieldSpeed(actor);
}

bool CanHit(const MpActor& actor, const HitData& hitData,
            const std::chrono::duration<float>& timePassed)
{
  return timePassed.count() >= SecondsBetweenBlows(actor, hitData);
}

// Thornswood #8647. Each hand swings on its own clock, so a dual wielder's
// strike is paced by that hand's last hit and never thrown away because the
// other hand struck a moment before. Of the hands holding the hit's weapon
// that its attack swings (Thornswood #9063), the one whose last hit is
// oldest struck. Unarmed attacks keep one clock, as a creature has one
// attack.
size_t PickHitHand(const MpActor& actor, const HitData& hitData)
{
  constexpr size_t kRightHand = 1;
  if (IsUnarmedAttack(hitData.source)) {
    return kRightHand;
  }
  const auto attack = ActorCombatValues::AttackOf(actor, hitData);
  const auto weapons = actor.GetEquippedWeapon();
  std::optional<size_t> picked;
  for (size_t hand = 0; hand < weapons.size(); ++hand) {
    if (!weapons[hand] || weapons[hand]->baseId != hitData.source ||
        (attack && !ActorCombatValues::AttackSwingsHand(*attack, hand))) {
      continue;
    }
    if (!picked ||
        actor.GetLastHitTime(std::nullopt, hand) <
          actor.GetLastHitTime(std::nullopt, *picked)) {
      picked = hand;
    }
  }
  return picked.value_or(kRightHand);
}

// THORNSWOOD PATCH (Thornswood #9823). How far the bow was drawn for the shot
// that hit, 1 for a blow that is no shot. Two shots can be in the air at
// once, so it is the one whose flight fits the way to the target
// (MpActor::TakeShotPower), by its projectile's own speed.
float ShotPowerOf(MpActor& aggressor, const MpActor& target,
                  const HitData& hitData)
{
  const auto shot = ActorCombatValues::ShotAmmo(aggressor, hitData);
  const auto ammo = espm::Convert<espm::AMMO>(shot.rec);
  if (!ammo) {
    return 1.f;
  }
  auto* world = aggressor.GetParent();
  const uint32_t projectileId =
    ammo->GetData(world->GetEspmCache()).projectile;
  float speed = 0.f;
  if (projectileId) {
    speed = espm::GetData<espm::PROJ>(shot.ToGlobalId(projectileId), world)
              .speed;
  }
  return aggressor.TakeShotPower(
    shot.ToGlobalId(shot.rec->GetId()),
    (target.GetPos() - aggressor.GetPos()).Length(), speed,
    std::chrono::steady_clock::now());
}

bool ShouldBeBlocked(const MpActor& aggressor, const MpActor& target)
{
  NiPoint3 targetViewDirection = target.GetViewDirection();
  NiPoint3 aggressorDirection = aggressor.GetPos() - target.GetPos();
  if (targetViewDirection * aggressorDirection <= 0) {
    return false;
  }
  float angle =
    std::acos((targetViewDirection * aggressorDirection) /
              (targetViewDirection.Length() * aggressorDirection.Length()));
  return angle < 1;
}

// Whether the server sees the target block this hit: a block raised (the
// animation events and the movement the target's machine sends), the
// aggressor in front of it, and a bow or crossbow shot blocked only by a
// shield. The client's own flag can only add a block to this, never take one
// away. Decided before the OnHit event, so the event carries the block the
// damage is worked out with; the gamemode charges a block's stamina from it
// (Thornswood #1386), and a hit a server NPC lands has no client flag at all.
bool IsHitBlockedByServer(const MpActor& aggressor, MpActor& targetActor,
                          const HitData& hitData)
{
  if (!targetActor.IsBlockActive() ||
      !ShouldBeBlocked(aggressor, targetActor)) {
    return false;
  }

  bool isRemoteBowAttack = false;

  auto sourceLookupResult =
    targetActor.GetParent()->GetEspm().GetBrowser().LookupById(hitData.source);
  if (sourceLookupResult.rec &&
      sourceLookupResult.rec->GetType() == espm::WEAP::kType) {
    auto weapData =
      espm::GetData<espm::WEAP>(hitData.source, targetActor.GetParent());
    if (weapData.weapDNAM) {
      if (weapData.weapDNAM->animType == espm::WEAP::AnimType::Bow ||
          weapData.weapDNAM->animType == espm::WEAP::AnimType::Crossbow) {
        if (!hitData.isBashAttack) {
          isRemoteBowAttack = true;
        }
      }
    }
  }

  bool isBlockingByShield = false;

  auto targetActorEquipmentEntries = targetActor.GetEquipment().inv.entries;
  for (auto& entry : targetActorEquipmentEntries) {
    if (entry.GetWorn() != Inventory::Worn::None) {
      auto res =
        targetActor.GetParent()->GetEspm().GetBrowser().LookupById(
          entry.baseId);
      if (res.rec && res.rec->GetType() == espm::ARMO::kType) {
        auto data =
          espm::GetData<espm::ARMO>(entry.baseId, targetActor.GetParent());
        bool isShield = data.equipSlotId > 0;
        if (isShield) {
          isBlockingByShield = isShield;
        }
      }
    }
  }

  return !isRemoteBowAttack || isBlockingByShield;
}

// A killing blow may rotate the target's runtime, but not its body identity.
// Keep both participants alive across Papyrus and network callbacks, and stop
// the hit if either ownership session or the target body is replaced.
class HitActorLease
{
public:
  HitActorLease(MpActor& aggressor, MpActor& target)
    : aggressor(aggressor), target(target)
    , heldAggressor(aggressor.GetParent()->LookupFormById(aggressor.GetFormId()))
    , heldTarget(target.GetParent()->LookupFormById(target.GetFormId()))
    , aggressorRuntime(aggressor.GetRuntimeIdentity())
    , targetLife(target.GetRuntimeLifeIdentity())
  {}

  bool Current() const
  {
    return heldAggressor.get() == &aggressor && heldTarget.get() == &target &&
      aggressor.HasRuntimeIdentity(aggressorRuntime) && targetLife != 0 &&
      target.GetRuntimeLifeIdentity() == targetLife &&
      target.GetParent()->LookupFormById(target.GetFormId()).get() == &target;
  }

private:
  MpActor& aggressor;
  MpActor& target;
  std::shared_ptr<MpForm> heldAggressor, heldTarget;
  uint64_t aggressorRuntime, targetLife;
};
}

namespace {
// Thornswood #6720. The event a server NPC's swing is played with, from its
// own race's attacks. Until 27 Nov 2026 every swing was "attackStart", or
// "AttackStartH2HRight" without a weapon. The playable races list both, but
// creatures list neither (SkeeverRace: attackStart_Attack1,
// attackStart_SkeeverLungeShort...; FrostbiteSpiderRace: attackStart_Bite1,
// AttackStart_LeftChop...), and nor do draugr and skeletons
// (attackStart1HMSwipe, attackStartGSChop...), so their games were sent an
// event their behavior does not have and showed no swing while the damage
// landed (measured from the five masters on ThornswoodRP/skymp#223's CI).
//
// The swing is a standard attack of the race: not a bash nor a power attack.
// With a weapon it is also one that swings the hand holding the weapon
// (ActorCombatValues::AttackSwingsHand, the rule OnHit refuses a blow by,
// Thornswood #9063): a left attack swings the left hand. Unarmed, every hand
// strikes, so a left attack is a blow too. Until 23 Dec 2026 left and
// rotating attacks were never swung, and every attack of the flame and storm
// atronach (left) and the dwarven spider (rotating) is one, so those never
// attacked at all (Thornswood #10007, read from the five masters on One). A
// rotating attack turns the attacker as it strikes; nothing in the game
// keeps it from an NPC.
//
// Only an attack the NPC's behaviour graph plays a blow for is a swing: one
// the attack timing table times for this hand (timed). A race's records list
// attacks its graph strikes nothing with (an elk lists 12 and its graph
// times one, a wolf 9 and its graph 4; the trial content build on the box,
// 23 Dec 2026). Until then the engine picked
// among them all, and an NPC that drew an untimed one never swung again,
// since the turn only moves on with a swing. The event the playable races use stays when
// the race lists it. Otherwise, with a weapon whose family the race names
// its attacks by (1HM, 2HM, GS, H2H), only those; then the attacks take
// turns. A race with no standard attack has no swing to show: empty.
//
// Thornswood #8986. With a bow or a crossbow in melee the blow is a bash
// (hit.isBashAttack), and the game swings it as the race's bash, not as a
// standard attack: the people's attackStart with a bow in hand draws the
// bow and plays no blow at all (Skyrim - Animations.bsa, read on the box on
// 22 Dec 2026). So a bash is one of the race's bashes that is not a power
// bash, taking turns the same way.
//
// Thornswood #10552. A power attack is picked by the same rules from the
// race's power attacks, less those it could not be making: one struck going
// backwards (attackStartBackwardPower) or out of a sprint, neither of which a
// server NPC ever does. The race's record gives both the same angles as the
// rest, so the event's name tells them. The people's is the standing one.
std::string PickServerNpcAttackEvent(WorldState& worldState, uint32_t raceId,
                                     uint32_t source, bool unarmed,
                                     ActionListener::ServerNpcBlow blow,
                                     uint32_t turn, size_t hand,
                                     const std::function<bool(const std::string&)>& timed)
{
  using Race = espm::RACE::Data;
  using Blow = ActionListener::ServerNpcBlow;
  constexpr uint32_t kNotStandard = Race::kAttackBash | Race::kAttackPower;
  const auto lower = [](std::string text) {
    std::transform(text.begin(), text.end(), text.begin(),
                   [](unsigned char c) { return std::tolower(c); });
    return text;
  };
  std::vector<std::string> strikes, bashes;
  for (const auto& attack :
       ActorCombatValues::RaceAttacks(worldState, raceId)) {
    if (attack.event.empty() || !timed(attack.event)) continue;
    const bool wanted = blow == Blow::Power
      ? (attack.flags & kNotStandard) == Race::kAttackPower &&
        lower(attack.event).find("sprint") == std::string::npos &&
        lower(attack.event).find("back") == std::string::npos
      : !(attack.flags & kNotStandard);
    if (wanted) {
      if (unarmed || ActorCombatValues::AttackSwingsHand(attack, hand)) {
        strikes.push_back(attack.event);
      }
    } else if ((attack.flags & Race::kAttackBash) &&
               !(attack.flags & Race::kAttackPower)) {
      bashes.push_back(attack.event);
    }
  }
  if (blow == Blow::Bash) {
    return bashes.empty() ? std::string() : bashes[turn % bashes.size()];
  }
  const std::string preferred = blow == Blow::Power
    ? "attackpowerstartinplace"
    : unarmed ? "attackstarth2hright" : "attackstart";
  for (const auto& event : strikes) {
    if (lower(event) == preferred) return event;
  }
  std::string family = "h2h";
  if (!unarmed) {
    family.clear();
    const auto weapon = espm::GetData<espm::WEAP>(source, &worldState).weapDNAM;
    if (weapon) {
      switch (weapon->animType) {
        case espm::WEAP::AnimType::OneHandSword:
        case espm::WEAP::AnimType::OneHandDagger:
        case espm::WEAP::AnimType::OneHandAxe:
        case espm::WEAP::AnimType::OneHandMace:
          family = "1hm";
          break;
        case espm::WEAP::AnimType::TwoHandSword:
          family = "gs";
          break;
        case espm::WEAP::AnimType::TwoHandAxe:
          family = "2hm";
          break;
        default:
          break;
      }
    }
  }
  std::vector<std::string> ofFamily;
  for (const auto& event : strikes) {
    if (!family.empty() && lower(event).find(family) != std::string::npos) {
      ofFamily.push_back(event);
    }
  }
  const auto& choices = ofFamily.empty() ? strikes : ofFamily;
  if (choices.empty()) return {};
  return choices[turn % choices.size()];
}
}

namespace {
// Whether target is within the aggressor's reach for hit: the weapon's or
// the race's reach, and a little of the target's own size, up to 300 units.
bool InServerNpcReach(const MpActor& aggressor, const MpActor& target,
                      const HitData& hit)
{
  const auto reach = GetReach(aggressor, hit);
  const auto distance = (target.GetPos() - aggressor.GetPos()).Length();
  // Keep creature bounds finite, instead of the old unlimited PvE reach.
  const auto bounds = target.GetBounds();
  const auto allowance = std::min(96.f, std::max(16.f,
    std::hypot(float(bounds.pos2[0]), float(bounds.pos2[1]))));
  return std::isfinite(reach) && reach > 0 && std::isfinite(distance) &&
    distance <= std::min(300.f, reach + allowance);
}

// Whether the server may have this actor act now: a standing NPC of its own.
bool CanServerNpcAct(const MpActor* actor)
{
  return actor && actor->IsServerControlled() &&
    !actor->IsServerNpcStaggered() && !actor->IsFrozen() &&
    !actor->IsCreatedAsPlayer() && actor->GetProfileId() < 0 &&
    actor->GetUserId() == Networking::InvalidUserId && !actor->IsDead() &&
    !actor->IsDisabled();
}

// Whether the server may have aggressor strike at target now: a standing
// NPC of its own, and a living target in the same cell who, if a person, is
// in the game.
bool CanServerNpcStrike(const MpActor* aggressor, const MpActor* target)
{
  return CanServerNpcAct(aggressor) && target && aggressor != target &&
    !((target->IsCreatedAsPlayer() || target->GetProfileId() >= 0) &&
      target->GetUserId() == Networking::InvalidUserId) &&
    !target->IsDead() && !target->IsDisabled() &&
    aggressor->GetCellOrWorld() == target->GetCellOrWorld();
}

// How many times faster than its clip an attack with this weapon plays: the
// people's swings play at the weapon's speed, the graph's weaponSpeedMult:
// the weapon's own speed (WEAP DNAM), times the actor's WeaponSpeedMult when
// an effect has set it (0, its default, is none).
float ServerNpcAttackSpeed(const MpActor& aggressor, const AttackTiming& timing,
                           float weaponSpeed)
{
  if (!timing.atWeaponSpeed) return 1.f;
  const float speedMult =
    ActorCombatValues::Get(aggressor, espm::ActorValue::WeaponSpeedMult);
  return weaponSpeed * (speedMult > 0.f ? speedMult : 1.f);
}

std::chrono::milliseconds SecondsToMs(float seconds)
{
  return std::chrono::milliseconds(std::lround(seconds * 1000.f));
}

// Thornswood #10192. The bow or crossbow a server NPC can shoot: in its
// hands, with arrows or bolts for it worn, and with its race's draw and
// release in the attack timing table.
struct ServerNpcBow
{
  uint32_t weaponId = 0;
  float weaponSpeed = 1.f;
  // How far off it shoots.
  float range = 0.f;
  // The arrow's speed, and how long one is in the air at most, in seconds.
  float arrowSpeed = 0.f;
  float arrowLife = 0.f;
  const char* drawEvent = "";
  const AttackTiming* draw = nullptr;
  const AttackTiming* release = nullptr;
};

constexpr const char* kLooseEvent = "attackRelease";

const espm::WEAP::DNAM* FindBowData(const MpActor& actor, uint32_t weaponId)
{
  auto& world = *actor.GetParent();
  const auto weapon = espm::Convert<espm::WEAP>(
    world.GetEspm().GetBrowser().LookupById(weaponId).rec);
  const auto dnam =
    weapon ? weapon->GetData(world.GetEspmCache()).weapDNAM : nullptr;
  const bool isBow = dnam && std::isfinite(dnam->speed) && dnam->speed > 0 &&
    (dnam->animType == espm::WEAP::AnimType::Bow ||
     dnam->animType == espm::WEAP::AnimType::Crossbow);
  return isBow ? dnam : nullptr;
}

// The bow or crossbow in its hands, 0 for none.
uint32_t FindHeldBow(const MpActor& actor)
{
  if (!actor.GetParent() || !actor.GetParent()->HasEspm()) return 0;
  for (const auto& equipped : actor.GetEquippedWeapon()) {
    if (equipped && actor.GetInventory().HasItem(equipped->baseId) &&
        FindBowData(actor, equipped->baseId)) {
      return equipped->baseId;
    }
  }
  return 0;
}

// What the actor shoots with this bow of its and these arrows or bolts.
std::optional<ServerNpcBow> ReadServerNpcBow(
  const MpActor& actor, uint32_t weaponId,
  const espm::LookupResult& ammoLookup)
{
  auto* world = actor.GetParent();
  auto& browser = world->GetEspm().GetBrowser();
  auto& cache = world->GetEspmCache();
  const auto dnam = FindBowData(actor, weaponId);
  if (!dnam) return std::nullopt;
  const auto data = espm::GetData<espm::WEAP>(weaponId, world);
  const bool isCrossbow = dnam->animType == espm::WEAP::AnimType::Crossbow;
  const auto ammo = espm::Convert<espm::AMMO>(ammoLookup.rec);
  if (!ammo || !actor.GetInventory().HasItem(ammoLookup.ToGlobalId(
                 ammoLookup.rec->GetId()))) {
    return std::nullopt;
  }
  const auto ammoData = ammo->GetData(cache);
  if (ammoData.isBolt != isCrossbow) return std::nullopt;
  const auto projectile = espm::Convert<espm::PROJ>(
    browser.LookupById(ammoLookup.ToGlobalId(ammoData.projectile)).rec);
  if (!projectile) return std::nullopt;
  const auto flight = projectile->GetData(cache);
  if (!(flight.speed > 0.f) || !(flight.range > 0.f)) return std::nullopt;

  ServerNpcBow bow;
  bow.weaponId = weaponId;
  bow.weaponSpeed = dnam->speed;
  bow.arrowSpeed = flight.speed;
  bow.arrowLife = flight.range / flight.speed;
  // The weapon's own range, or where the game's arrows stop being any use
  // when the record leaves it open, as the Falmer's bows do.
  bow.range = std::min(
    flight.range,
    data.rangeMax > 0.f
      ? data.rangeMax
      : world->GetGameSetting("fArrowMaxDistance", 2000.f));
  // Every race draws a bow on the one event (Skyrim - Animations.bsa, read
  // on 23 Dec 2026): people, draugr, skeletons, Falmer, rieklings, Dwarven
  // spheres and ballistas. People raise a crossbow on its own.
  bow.drawEvent = isCrossbow ? "crossbowAttackStart" : "bowAttackStart";
  const auto graph = ActorCombatValues::BehaviorGraph(actor);
  const char* hand =
    AttackTimings::kHands[static_cast<size_t>(dnam->animType)];
  bow.draw = world->attackTimings.Find(graph, bow.drawEvent, hand);
  bow.release = world->attackTimings.Find(graph, kLooseEvent, hand);
  if (!bow.draw || !bow.release || bow.release->hits.empty()) {
    static std::unordered_set<std::string> said;
    if (!world->attackTimings.Empty() &&
        said.insert(graph + " " + hand).second) {
      spdlog::error("FindServerNpcBow - the attack timings have no draw and "
                    "release for '{}' with a {}; {:x} does not shoot",
                    graph, hand, actor.GetFormId());
    }
    return std::nullopt;
  }
  return bow;
}

std::optional<ServerNpcBow> FindServerNpcBow(const MpActor& actor)
{
  const auto held = FindHeldBow(actor);
  if (!held) return std::nullopt;
  HitData shot{};
  shot.source = held;
  return ReadServerNpcBow(actor, held,
                          ActorCombatValues::ShotAmmo(actor, shot));
}

float RandomBetween(float from, float to)
{
  static std::mt19937 generator{ std::random_device{}() };
  return std::uniform_real_distribution<float>(std::min(from, to),
                                               std::max(from, to))(generator);
}
}

float ActionListener::GetServerNpcShotRange(const MpActor& actor)
{
  const auto bow = FindServerNpcBow(actor);
  return bow ? bow->range : 0.f;
}

float ActionListener::GetServerNpcSpareShotRange(const MpActor& actor)
{
  if (!actor.GetParent() || !actor.GetParent()->HasEspm() ||
      FindHeldBow(actor)) {
    return 0.f;
  }
  const auto best = actor.FindBestWeapon(MpActor::WeaponChoice::Any);
  if (!best.count || !FindBowData(actor, best.baseId)) return 0.f;
  const auto ammo = actor.FindBestAmmo(best.baseId);
  if (!ammo.count) return 0.f;
  const auto bow = ReadServerNpcBow(
    actor, best.baseId,
    actor.GetParent()->GetEspm().GetBrowser().LookupById(ammo.baseId));
  return bow ? bow->range : 0.f;
}

bool ActionListener::HasServerNpcSpareBlade(const MpActor& actor)
{
  return FindHeldBow(actor) != 0 &&
    actor.FindBestWeapon(MpActor::WeaponChoice::Melee).count > 0;
}

/*
  Thornswood #10192. An archer somebody reached takes the best melee weapon it
  carries, and its bow again when they are away.

  Until 28 Dec 2026 it kept the bow in its hands whatever came near, and
  struck with it: a bash, which did 0.15 to 0.55 damage on Dev, also from an
  archer with an axe in its pack. Skyrim's own archers take the axe.

  Not in the middle of a swing or a shot. A weapon taken up while the old one
  was out is out as well, and its first blow or shot waits as after any draw.
*/
bool ActionListener::ServerNpcSwapWeapon(uint32_t actorId)
{
  auto& world = partOne.worldState;
  const auto form = world.LookupFormByIdNoLoad(actorId);
  const auto actor = form ? form->AsActor() : nullptr;
  if (!CanServerNpcAct(actor) ||
      world.GetTimerNow() < actor->GetServerSwingEnd()) {
    return false;
  }
  if (HasServerNpcSpareBlade(*actor)) {
    actor->EquipBestWeapon(MpActor::WeaponChoice::Melee);
  } else if (GetServerNpcSpareShotRange(*actor) > 0.f) {
    actor->EquipBestWeapon();
  } else {
    return false;
  }
  if (actor->IsWeaponDrawn()) {
    actor->DrawServerWeapon(std::chrono::steady_clock::now());
  }
  return true;
}

/*
  Thornswood #10192. A server NPC shoots its bow at target.

  Until 23 Dec 2026 the server had no ranged attack at all: an NPC with a bow
  walked up to whoever it fought and hit them with it, a bash, and no arrow
  ever flew.

  A shot is played by the archer's own animation events, as a person's is:
  the draw (bowAttackStart), which takes as long as its race's clip does, a
  moment's hold, then attackRelease, on which every game looses an arrow from
  its own copy of the archer. That event names the target (aimedAt), and each
  game aims its copy's arrow there as Skyrim aims an NPC's: with the arrow's
  fall and the target's movement counted in, and the archer's own scatter.

  Whether a person is hit is what that person's own game shows: the arrow
  flies there past the walls, pillars and people that are there, and they may
  step out of its way. That game reports the hit, and OnHit takes it once for
  each arrow shot. What the hit does is the server's to work out, as for any
  other. An NPC has no game of its own, so LandServerNpcShot settles that.
*/
uint32_t ActionListener::ServerNpcShoot(uint32_t aggressorId,
                                        uint32_t targetId)
{
  auto& world = partOne.worldState;
  auto aggressorForm = world.LookupFormByIdNoLoad(aggressorId);
  auto targetForm = world.LookupFormByIdNoLoad(targetId);
  auto aggressor = aggressorForm ? aggressorForm->AsActor() : nullptr;
  auto target = targetForm ? targetForm->AsActor() : nullptr;
  if (!CanServerNpcStrike(aggressor, target)) return 0;
  const auto bow = FindServerNpcBow(*aggressor);
  if (!bow ||
      !((target->GetPos() - aggressor->GetPos()).Length() <= bow->range)) {
    return 0;
  }
  const auto toCount = [](std::chrono::milliseconds ms) {
    return static_cast<uint32_t>(std::max<int64_t>(1, ms.count()));
  };
  using std::chrono::duration_cast;
  using std::chrono::milliseconds;

  // The bow comes out first (Thornswood #6720), and has to be in the hands
  // before the draw or no game plays it. The people's crossbow takes longest
  // to be ready, 1.47 s (CrossBow_Equip's WeapEquip_Out), their bow 1.17 s.
  constexpr milliseconds kInHands{ 1500 };
  const auto steadyNow = std::chrono::steady_clock::now();
  if (!aggressor->IsWeaponDrawn()) {
    aggressor->DrawServerWeapon(steadyNow);
    return toCount(kInHands);
  }
  const auto sinceDrawn = duration_cast<milliseconds>(
    steadyNow - aggressor->GetServerWeaponDrawnAt());
  if (sinceDrawn < kInHands) return toCount(kInHands - sinceDrawn);

  const auto now = world.GetTimerNow();
  if (now < aggressor->GetServerSwingEnd()) {
    return toCount(
      duration_cast<milliseconds>(aggressor->GetServerSwingEnd() - now));
  }

  UpdateAnimationMessage animation;
  animation.idx = aggressor->GetIdx();
  animation.data.animEventName = bow->drawEvent;
  const auto last = aggressor->GetLastAnimEvent();
  animation.data.numChanges = last ? last->numChanges + 1 : 1;
  const HitActorLease lease(*aggressor, *target);
  partOne.animationSystem.Process(aggressor, animation.data);
  if (!lease.Current()) return 0;
  aggressor->PublishServerAttackAnimation(animation.data);

  const float hold = RandomBetween(
    world.GetGameSetting("fCombatRangedAttackHoldTimeMin", 0.25f),
    world.GetGameSetting("fCombatRangedAttackHoldTimeMax", 1.5f));
  const auto untilLoose =
    SecondsToMs(bow->draw->length /
                  ServerNpcAttackSpeed(*aggressor, *bow->draw,
                                       bow->weaponSpeed) +
                hold);
  const auto whole = untilLoose +
    SecondsToMs(bow->release->length /
                ServerNpcAttackSpeed(*aggressor, *bow->release,
                                     bow->weaponSpeed));
  const uint64_t swing = aggressor->BeginServerSwing(now + whole, now + untilLoose);
  world.SetTimer(untilLoose)
    .Then([this, aggressorId,
           aggressorRuntime = aggressor->GetRuntimeIdentity(), swing, targetId,
           targetLife = target->GetRuntimeLifeIdentity()](Viet::Void) {
      LooseServerNpcShot(aggressorId, aggressorRuntime, swing, targetId,
                         targetLife);
    });
  return toCount(whole);
}

// The end of a drawn shot: the arrow goes, unless the archer died or was
// staggered over it. It goes also when the target fell or left meanwhile, so
// no archer is left standing with its bow drawn; it is aimed at nobody then.
void ActionListener::LooseServerNpcShot(uint32_t aggressorId,
                                        uint64_t aggressorRuntime,
                                        uint64_t swing, uint32_t targetId,
                                        uint64_t targetLife)
{
  auto& world = partOne.worldState;
  auto aggressorForm = world.LookupFormByIdNoLoad(aggressorId);
  auto targetForm = world.LookupFormByIdNoLoad(targetId);
  auto aggressor = aggressorForm ? aggressorForm->AsActor() : nullptr;
  auto target = targetForm ? targetForm->AsActor() : nullptr;
  if (!aggressor || !aggressor->HasRuntimeIdentity(aggressorRuntime) ||
      !aggressor->IsServerSwingCurrent(swing)) {
    return;
  }
  const bool aimed = targetLife && CanServerNpcStrike(aggressor, target) &&
    target->GetRuntimeLifeIdentity() == targetLife;
  const auto bow = FindServerNpcBow(*aggressor);

  UpdateAnimationMessage animation;
  animation.idx = aggressor->GetIdx();
  animation.data.animEventName = kLooseEvent;
  const auto last = aggressor->GetLastAnimEvent();
  animation.data.numChanges = last ? last->numChanges + 1 : 1;
  if (aimed) animation.data.aimedAt = targetId;
  // Held: the event may take stamina, which tells the gamemode.
  const auto held = world.LookupFormById(aggressorId);
  partOne.animationSystem.Process(aggressor, animation.data);
  if (!held || !aggressor->HasRuntimeIdentity(aggressorRuntime) ||
      !aggressor->IsServerSwingCurrent(swing)) {
    return;
  }
  aggressor->PublishServerAttackAnimation(animation.data);
  if (!aimed || !bow) return;

  const float loosedAt = bow->release->hits.front() /
    ServerNpcAttackSpeed(*aggressor, *bow->release, bow->weaponSpeed);
  if (target->IsCreatedAsPlayer() || target->GetProfileId() >= 0) {
    // Their game may play the shot and report its hit a little late.
    constexpr std::chrono::seconds kReportDelay{ 2 };
    aggressor->NoteServerShot(bow->weaponId,
                              world.GetTimerNow() +
                                SecondsToMs(loosedAt + bow->arrowLife) +
                                kReportDelay);
    return;
  }

  const NiPoint3 flight = target->GetPos() - aggressor->GetPos();
  const float distance = flight.Length();
  // The game's own scatter (TESObjectWEAP::Fire): a random turn off the aim
  // in any direction, up to fBowNPCSpreadAngle for an archer of no skill and
  // none for one of 100.
  constexpr float kDegree = 3.14159265f / 180.f;
  const float skill =
    ActorCombatValues::Get(*aggressor, espm::ActorValue::Marksman);
  const float spread = kDegree *
    world.GetGameSetting("fBowNPCSpreadAngle", 4.f) *
    std::min(1.f, std::max(0.f, (100.f - skill) * 0.01f));
  const float off = distance * std::tan(RandomBetween(0.f, spread));
  const float direction = RandomBetween(0.f, 360.f * kDegree);
  const auto bounds = target->GetBounds();
  const float halfWidth = std::max(
    16.f, std::hypot(float(bounds.pos2[0]), float(bounds.pos2[1])));
  const float halfHeight =
    std::max(16.f, float(bounds.pos2[2] - bounds.pos1[2]) / 2.f);
  if (std::abs(off * std::cos(direction)) > halfWidth ||
      std::abs(off * std::sin(direction)) > halfHeight) {
    return;
  }
  world.SetTimer(SecondsToMs(loosedAt + distance / bow->arrowSpeed))
    .Then([this, aggressorId, aggressorRuntime, targetId, targetLife,
           weaponId = bow->weaponId](Viet::Void) {
      LandServerNpcShot(aggressorId, aggressorRuntime, targetId, targetLife,
                        weaponId);
    });
}

// A server NPC's arrow reaches another NPC.
void ActionListener::LandServerNpcShot(uint32_t aggressorId,
                                       uint64_t aggressorRuntime,
                                       uint32_t targetId, uint64_t targetLife,
                                       uint32_t weaponId)
{
  auto aggressorForm = partOne.worldState.LookupFormByIdNoLoad(aggressorId);
  auto targetForm = partOne.worldState.LookupFormByIdNoLoad(targetId);
  auto aggressor = aggressorForm ? aggressorForm->AsActor() : nullptr;
  auto target = targetForm ? targetForm->AsActor() : nullptr;
  if (!aggressor || !target ||
      !aggressor->HasRuntimeIdentity(aggressorRuntime) ||
      target->GetRuntimeLifeIdentity() != targetLife || target->IsDead() ||
      target->IsDisabled() ||
      aggressor->GetCellOrWorld() != target->GetCellOrWorld()) {
    return;
  }
  HitData hit{};
  hit.aggressor = aggressorId;
  hit.target = targetId;
  hit.source = weaponId;
  OnWeaponHit(aggressor, target, hit, false, true);
}

// A person's game reports that a server NPC's arrow hit them. The server
// takes the report from the one who was hit, only of a bow or crossbow the
// NPC shot, and once for each arrow; the rest of what the hit says, but for
// a raised shield, is the server's to know. False when it was no such arrow.
bool ActionListener::TakeServerNpcShotHit(MpActor& aggressor,
                                          MpActor& reporter,
                                          const HitData& reported)
{
  if ((reported.target != 0x14 && reported.target != reporter.GetFormId()) ||
      !ActorCombatValues::IsBowOrCrossbowShot(partOne.worldState, reported) ||
      reporter.IsDead() ||
      aggressor.GetCellOrWorld() != reporter.GetCellOrWorld() ||
      !aggressor.TakeServerShot(reported.source)) {
    return false;
  }
  HitData hit{};
  hit.aggressor = aggressor.GetFormId();
  hit.target = reporter.GetFormId();
  hit.source = reported.source;
  hit.projectile = reported.projectile;
  hit.isHitBlocked = reported.isHitBlocked;
  OnWeaponHit(&aggressor, &reporter, hit, false, true);
  return true;
}

namespace {
// What a server NPC strikes with in melee.
struct ServerNpcWeapon
{
  uint32_t source = 0x1f4;
  // The hand holding the weapon swung, as GetEquippedWeapon numbers them (0
  // left, 1 right); unarmed, the right, as PickHitHand takes it.
  size_t hand = 1;
  float speed = 0.f;
  // A bow in melee uses a bash; its shot is ServerNpcShoot.
  bool bow = false;
  // The graph the NPC's race plays for its sex, and the row of the attack
  // timing table for the weapon in hand (Thornswood #8986).
  std::string graph;
  const char* row = AttackTimings::kAnyHand;
};

std::optional<ServerNpcWeapon> FindServerNpcWeapon(const MpActor& actor)
{
  auto& world = *actor.GetParent();
  ServerNpcWeapon result;
  const auto equippedWeapons = actor.GetEquippedWeapon();
  for (size_t h = 0; h < equippedWeapons.size(); ++h) {
    const auto& equipped = equippedWeapons[h];
    if (!equipped) continue;
    if (!actor.GetInventory().HasItem(equipped->baseId)) return std::nullopt;
    const auto record = world.GetEspm().GetBrowser().LookupById(equipped->baseId);
    auto weapon = espm::Convert<espm::WEAP>(record.rec);
    if (!weapon) continue;
    const auto data = weapon->GetData(world.GetEspmCache()).weapDNAM;
    if (!data || !std::isfinite(data->speed) || data->speed <= 0 ||
        !std::isfinite(data->reach) || data->reach <= 0) return std::nullopt;
    result.bow = data->animType == espm::WEAP::AnimType::Bow ||
      data->animType == espm::WEAP::AnimType::Crossbow;
    result.source = equipped->baseId;
    result.hand = h;
    break;
  }
  const auto weapon = espm::GetData<espm::WEAP>(result.source, &world).weapDNAM;
  if (!weapon || !std::isfinite(weapon->speed) || weapon->speed <= 0) {
    return std::nullopt;
  }
  result.speed = weapon->speed;
  result.graph = ActorCombatValues::BehaviorGraph(actor);
  const auto animType = static_cast<size_t>(weapon->animType);
  if (animType < std::size(AttackTimings::kHands)) {
    result.row = AttackTimings::kHands[animType];
  }
  return result;
}

std::string PickServerNpcBlow(const MpActor& actor,
                              const ServerNpcWeapon& weapon,
                              ActionListener::ServerNpcBlow blow, uint32_t turn)
{
  auto& world = *actor.GetParent();
  return PickServerNpcAttackEvent(
    world, actor.GetRaceId(), weapon.source, IsUnarmedAttack(weapon.source),
    blow, turn, weapon.hand, [&](const std::string& event) {
      return world.attackTimings.Find(weapon.graph, event, weapon.row) !=
        nullptr;
    });
}
}

ActionListener::ServerNpcMoves ActionListener::GetServerNpcMoves(
  const MpActor& actor) const
{
  ServerNpcMoves moves;
  const auto weapon = FindServerNpcWeapon(actor);
  // With a bow in hand every blow is the bash it makes already.
  if (weapon && !weapon->bow) {
    moves.power =
      !PickServerNpcBlow(actor, *weapon, ServerNpcBlow::Power, 0).empty();
    moves.bash =
      !PickServerNpcBlow(actor, *weapon, ServerNpcBlow::Bash, 0).empty();
  }
  moves.shield = actor.GetEquippedShield()[0].has_value();
  return moves;
}

bool ActionListener::ServerNpcAttack(uint32_t aggressorId, uint32_t targetId,
                                     ServerNpcBlow blow)
{
  auto aggressorForm = partOne.worldState.LookupFormByIdNoLoad(aggressorId);
  auto targetForm = partOne.worldState.LookupFormByIdNoLoad(targetId);
  auto aggressor = aggressorForm ? aggressorForm->AsActor() : nullptr;
  auto target = targetForm ? targetForm->AsActor() : nullptr;
  if (!CanServerNpcStrike(aggressor, target)) return false;

  HitData hit{};
  hit.aggressor = aggressorId;
  hit.target = targetId;
  const auto weapon = FindServerNpcWeapon(*aggressor);
  if (!weapon) return false;
  if (weapon->bow) blow = ServerNpcBlow::Bash;
  hit.source = weapon->source;
  hit.isBashAttack = blow == ServerNpcBlow::Bash;
  hit.isPowerAttack = blow == ServerNpcBlow::Power;
  if (!InServerNpcReach(*aggressor, *target, hit)) return false;
  // Thornswood #10536. It put its weapon away to cast with that hand
  // (ServerNpcCast), and takes it up again before it strikes.
  if (aggressor->GetEquipment().rightSpell.value_or(0) &&
      partOne.worldState.GetTimerNow() >= aggressor->GetServerSwingEnd()) {
    aggressor->EquipBestWeapon();
    if (aggressor->IsWeaponDrawn()) {
      aggressor->DrawServerWeapon(std::chrono::steady_clock::now());
    }
    return false;
  }
  const auto& graph = weapon->graph;
  const char* hand = weapon->row;
  const auto lastAnimation = aggressor->GetLastAnimEvent();
  const uint32_t swingNumber = lastAnimation ? lastAnimation->numChanges + 1 : 1;
  const std::string swingEvent =
    PickServerNpcBlow(*aggressor, *weapon, blow, swingNumber);
  // A race with no such power attack or bash (GetServerNpcMoves).
  if (swingEvent.empty() && !weapon->bow && blow != ServerNpcBlow::Swing) {
    return false;
  }
  if (swingEvent.empty()) {
    static std::unordered_set<std::string> said;
    if (said.insert(AttackTimings::Key(graph + " " +
                                       std::to_string(aggressor->GetRaceId()) +
                                       " " + hand))
          .second) {
      spdlog::error("ServerNpcAttack - race {:x} has no attack '{}' times "
                    "with {} (attack timings: {}); {:x} does not swing",
                    aggressor->GetRaceId(), graph, hand,
                    partOne.worldState.attackTimings.Empty() ? "none set"
                                                             : "set",
                    aggressorId);
    }
    return false;
  }
  // Thornswood #9063. The blow is struck with the attack it is played with.
  hit.attackEvent = swingEvent;
  // Thornswood #6720. A sheathed weapon is drawn first, and that is this
  // step's action; the swing comes on a later step. The draw is paced like a
  // swing: the first one waits the weapon's swing time after it.
  const auto now = std::chrono::steady_clock::now();
  if (!aggressor->IsWeaponDrawn()) {
    aggressor->DrawServerWeapon(now);
    return false;
  }
  const std::chrono::duration<float> sinceDraw =
    now - aggressor->GetServerWeaponDrawnAt();
  if (!CanHit(*aggressor, hit, sinceDraw)) return false;
  // Thornswood #8986. The swing runs as long as the attack its race's
  // behaviour graph plays for the event with this weapon in hand, and its
  // blows land at that clip's hit frames. Until 22 Dec 2026 the next swing
  // came as soon as the weapon speed floor allowed (CanHit, 0.77 s for a
  // bite) and the blow landed as the swing started, so a frostbite spider,
  // whose bites run 1.17 to 1.5 s and strike at 0.53 to 0.9 s, bit about
  // half again as often as anybody saw, each bite before it showed.
  const AttackTiming* timing =
    partOne.worldState.attackTimings.Find(graph, swingEvent, hand);
  // The pick took a timed attack, so it has its row.
  if (!timing) return false;
  const float speed = ServerNpcAttackSpeed(*aggressor, *timing, weapon->speed);
  const auto swingNow = partOne.worldState.GetTimerNow();
  if (swingNow < aggressor->GetServerSwingEnd()) return false;
  // Thornswood #10552. Nobody strikes from behind a raised shield but with
  // the shield itself.
  if (blow != ServerNpcBlow::Bash) aggressor->SetServerBlocking(false);
  UpdateAnimationMessage animation;
  animation.idx = aggressor->GetIdx();
  animation.data.animEventName = swingEvent;
  const auto last = aggressor->GetLastAnimEvent();
  animation.data.numChanges = last ? last->numChanges + 1 : 1;
  const HitActorLease lease(*aggressor, *target);
  partOne.animationSystem.Process(aggressor, animation.data);
  if (!lease.Current()) return false;
  aggressor->PublishServerAttackAnimation(animation.data);
  const uint64_t swing =
    aggressor->BeginServerSwing(
      swingNow + SecondsToMs(timing->length / speed),
      swingNow + SecondsToMs(timing->hits.empty() ? timing->length / speed
                                                  : timing->hits.front() / speed));
  const uint64_t aggressorRuntime = aggressor->GetRuntimeIdentity();
  const uint64_t targetLife = target->GetRuntimeLifeIdentity();
  auto* listener = this;
  for (const float at : timing->hits) {
    partOne.worldState.SetTimer(SecondsToMs(at / speed)).Then(
      [listener, aggressorId, aggressorRuntime, swing, targetId, targetLife,
       hit](Viet::Void) {
        listener->LandServerNpcBlow(aggressorId, aggressorRuntime, swing,
                                    targetId, targetLife, hit);
      });
  }
  return true;
}

// Thornswood #8986. The blow of a server NPC's swing, at its hit frame: only
// while that swing is still the NPC's (no later swing, no stagger, not dead),
// the target is the same life and still within reach in the same cell.
void ActionListener::LandServerNpcBlow(uint32_t aggressorId,
                                       uint64_t aggressorRuntime,
                                       uint64_t swing, uint32_t targetId,
                                       uint64_t targetLife, const HitData& hit)
{
  auto aggressorForm = partOne.worldState.LookupFormByIdNoLoad(aggressorId);
  auto targetForm = partOne.worldState.LookupFormByIdNoLoad(targetId);
  auto aggressor = aggressorForm ? aggressorForm->AsActor() : nullptr;
  auto target = targetForm ? targetForm->AsActor() : nullptr;
  if (!aggressor || !aggressor->HasRuntimeIdentity(aggressorRuntime) ||
      !aggressor->IsServerSwingCurrent(swing)) {
    return;
  }
  // Thornswood #10588. Its own effects may have it drop the weapon, which
  // still lands this blow (Enfeeble).
  partOne.worldState.GetMagicEffectScripts().OnAnimationEvent(aggressorId,
                                                              "HitFrame");
  if (partOne.worldState.LookupFormByIdNoLoad(aggressorId) != aggressorForm ||
      partOne.worldState.LookupFormByIdNoLoad(targetId) != targetForm) {
    return;
  }
  if (!target || !aggressor->HasRuntimeIdentity(aggressorRuntime) ||
      !aggressor->IsServerSwingCurrent(swing) || !targetLife ||
      target->GetRuntimeLifeIdentity() != targetLife || target->IsDead() ||
      target->IsDisabled() ||
      aggressor->GetCellOrWorld() != target->GetCellOrWorld() ||
      !InServerNpcReach(*aggressor, *target, hit)) {
    return;
  }
  OnWeaponHit(aggressor, target, hit, IsUnarmedAttack(hit.source), true);
}

namespace {
// THORNSWOOD PATCH (Thornswood #9538, #9591). Whether `lookup` is what the
// staff held in `hand` (0 left, 1 right) casts: the enchantment the staff's
// own record carries (EITM). Only a staff casts its enchantment; a sword's
// is cast by its hits.
bool IsHeldStaffEnchantment(MpActor& caster, size_t hand,
                            const espm::LookupResult& lookup)
{
  if (!lookup.rec || lookup.rec->GetType() != espm::ENCH::kType) {
    return false;
  }
  auto& world = *caster.GetParent();
  const auto held = caster.GetEquippedWeapon()[hand];
  if (!held) {
    return false;
  }
  const auto weapon =
    world.GetEspm().GetBrowser().LookupById(held->baseId);
  const auto* record = espm::Convert<espm::WEAP>(weapon.rec);
  if (!record) {
    return false;
  }
  const auto data = record->GetData(world.GetEspmCache());
  if (!data.weapDNAM ||
      data.weapDNAM->animType != espm::WEAP::AnimType::Staff ||
      !data.enchantmentFormId) {
    return false;
  }
  return weapon.ToGlobalId(data.enchantmentFormId) ==
    lookup.ToGlobalId(lookup.rec->GetId());
}
}

void ActionListener::OnHit(const RawMessageData& rawMsgData,
                           const HitMessage& msg)
{
  MpActor* myActor = partOne.serverState.ActorByUser(rawMsgData.userId);

  if (!myActor) {
    return spdlog::error(
      "ActionListener::OnHit - no Actor attached to userId {}",
      rawMsgData.userId);
  }

  MpActor* aggressor = nullptr;

  HitData hitData = msg.data;
  if (hitData.aggressor == 0x14) {
    aggressor = myActor;
    hitData.aggressor = aggressor->GetFormId();
  } else {
    aggressor = &partOne.worldState.GetFormAt<MpActor>(hitData.aggressor);
    if (aggressor->IsServerControlled()) {
      // Thornswood #10192. An arrow the server had it shoot hit this
      // person. Any other blow comes from a game that still runs the NPC.
      if (!TakeServerNpcShotHit(*aggressor, *myActor, msg.data) &&
          !TakeServerNpcSpellHit(*aggressor, *myActor, msg.data)) {
        partOne.SendHostStop(rawMsgData.userId, *aggressor);
      }
      return;
    }
    auto it = partOne.worldState.hosters.find(hitData.aggressor);
    if (it == partOne.worldState.hosters.end() ||
        it->second != myActor->GetFormId()) {
      spdlog::error("SendToNeighbours - No permission to send OnHit with "
                    "aggressor actor {:x}",
                    aggressor->GetFormId());
      return;
    }
  }

  if (!partOne.mounts.CanAttack(*aggressor)) return;

  if (hitData.target == 0x14) {
    hitData.target = myActor->GetFormId();
  }

  MpForm* targetForm = partOne.worldState.LookupFormById(hitData.target).get();
  MpObjectReference* targetRef =
    targetForm ? targetForm->AsObjectReference() : nullptr;
  if (!targetRef) {
    spdlog::error("ActionListener::OnHit - MpObjectReference not found for "
                  "hitData.target {:x}",
                  hitData.target);
    return;
  }

  const FormDesc& aggressorCellOrWorld = aggressor->GetCellOrWorld();
  const FormDesc& targetCellOrWorld = targetRef->GetCellOrWorld();

  if (aggressorCellOrWorld != targetCellOrWorld) {
    const auto& files = partOne.worldState.espmFiles;
    spdlog::error(
      "ActionListener::OnHit - aggressor and targetRef are in different cells "
      "or world. Aggressor: {:x}, targetRef: {:x}, cellOrWorld of aggressor: "
      "{:x}, cellOrWorld of targetRef: {:x}",
      aggressor->GetFormId(), targetRef->GetFormId(),
      aggressorCellOrWorld.ToFormId(files), targetCellOrWorld.ToFormId(files));
    return;
  }

  // A client's melee hit is not held to its reach (GetReach) here; one from
  // further than two exterior cells is refused.
  if (!ActorCombatValues::IsBowOrCrossbowShot(partOne.worldState, hitData)) {
    const NiPoint3& aggressorPos = aggressor->GetPos();
    const NiPoint3& targetPos = targetRef->GetPos();
    constexpr float kExteriorCellWidthUnits = 4096.f;
    if ((aggressorPos - targetPos).SqrLength() >
        kExteriorCellWidthUnits * kExteriorCellWidthUnits) {
      spdlog::error("ActionListener::OnHit - aggressor and targetRef are too "
                    "distant. Aggressor: {:x}, targetRef: {:x}",
                    aggressor->GetFormId(), targetRef->GetFormId());
      return;
    }
  }

  if (aggressor->IsDead()) {
    spdlog::debug(fmt::format("{:x} actor is dead and can't attack. "
                              "requesting respawn in order to fix death state",
                              aggressor->GetFormId()));
    aggressor->RespawnWithDelay(true);
    return;
  }

  auto sourceInEspm =
    partOne.GetEspm().GetBrowser().LookupById(hitData.source);

  // THORNSWOOD (Thornswood #8582). A client's game reports what an explosion
  // it set off reached. The server sets off its own explosions and deals
  // what they do (Explosions::Detonate), so these are not hits to deal.
  if (sourceInEspm.rec && sourceInEspm.rec->GetType() == espm::EXPL::kType) {
    spdlog::debug("ActionListener::OnHit {:x} - explosion {:x} on {:x} is "
                  "the server's to deal",
                  hitData.aggressor, hitData.source, hitData.target);
    return;
  }

  const bool isSourceSpell =
    sourceInEspm.rec && sourceInEspm.rec->GetType() == espm::SPEL::kType;

  // Thornswood #10534. A frozen person strikes nobody and holds no stream.
  // An arrow or a bolt that left their hands before the freeze still lands.
  if (aggressor->IsFrozen() &&
      !ActorCombatValues::IsBowOrCrossbowShot(partOne.worldState, hitData)) {
    const auto cast = SpellLanding::ReadHandCast(
      sourceInEspm, partOne.worldState.GetEspmCache());
    if (!cast || cast->castType == espm::SPEL::CastType::Concentration) {
      spdlog::info("ActionListener::OnHit {:x} - frozen, hit on {:x} with "
                   "{:x} refused",
                   hitData.aggressor, hitData.target, hitData.source);
      return;
    }
  }

  const auto equipment = aggressor->GetEquipment();

  if (isSourceSpell && equipment.IsSpellEquipped(hitData.source)) {
    if (aggressor->HasAuthoritativeSpellList() &&
        !aggressor->IsSpellLearned(hitData.source)) {
      spdlog::warn("ActionListener::OnHit {:x} - spell {:x} is not active",
                   aggressor->GetFormId(), hitData.source);
      return;
    }
    if (aggressor == myActor &&
        !SpellcastingRobes::CanCast(sourceInEspm, equipment,
          partOne.worldState.GetSpellcastingRobesFor(aggressor->GetFormId()),
          equipment.leftSpell == hitData.source || equipment.rightSpell == hitData.source)) {
      return;
    }
    OnSpellHit(aggressor, targetRef, hitData);
    return;
  }

  // THORNSWOOD PATCH (Thornswood #9591). A staff's bolt names the staff's
  // enchantment, which is what the game casts from it, never the staff. It
  // is a spell hit, checked against the staffs in the aggressor's hands as
  // OnSpellCast checks the cast, and not against the spell list, the spell
  // slots or the robe. Before this it fell through to the weapons below,
  // was in no equipment record, and did no damage.
  if (IsHeldStaffEnchantment(*aggressor, 0, sourceInEspm) ||
      IsHeldStaffEnchantment(*aggressor, 1, sourceInEspm)) {
    // Thornswood #10579. A person's staff hits with the casts its charge paid
    // for, each of them once on each target.
    if (aggressor == myActor &&
        !aggressor->HasSpellLanding(hitData.source, targetRef->GetFormId(),
                                    partOne.worldState.GetTimerNow())) {
      spdlog::info("ActionListener::OnHit {:x} - staff's {:x} on {:x} has no "
                   "cast left to land",
                   hitData.aggressor, hitData.source, hitData.target);
      return;
    }
    OnSpellHit(aggressor, targetRef, hitData);
    return;
  }

  // THORNSWOOD (Thornswood #10537). A scroll's bolt names the scroll, which
  // its cast used up. Its hits are those of a cast the server let through,
  // one on each target.
  if (sourceInEspm.rec &&
      sourceInEspm.rec->GetType() == espm::SCRL::kType) {
    if (aggressor->HasSpellLanding(hitData.source, targetRef->GetFormId(),
                                   partOne.worldState.GetTimerNow())) {
      OnSpellHit(aggressor, targetRef, hitData);
    } else {
      spdlog::info("ActionListener::OnHit {:x} - scroll {:x} on {:x} has no "
                   "cast left to land",
                   hitData.aggressor, hitData.source, hitData.target);
    }
    return;
  }

  const bool isUnarmed = IsUnarmedAttack(hitData.source);

  const bool boundWeapon = aggressor == myActor &&
    aggressor->HasActiveBoundWeapon(hitData.source,
                                    partOne.worldState.GetTimerNow());
  if (equipment.inv.HasItem(hitData.source) || isUnarmed || boundWeapon) {
    // Thornswood #9063 (upstream skymp #1151). A weapon swings only from a
    // hand that holds it: a blow whose attack swings a hand holding another
    // weapon or none is refused. A bow or crossbow shot names no attack.
    if (!isUnarmed && !boundWeapon) {
      if (const auto attack =
            ActorCombatValues::AttackOf(*aggressor, hitData)) {
        const auto weapons = aggressor->GetEquippedWeapon();
        bool held = false;
        for (size_t hand = 0; hand < weapons.size(); ++hand) {
          held = held ||
            (weapons[hand] && weapons[hand]->baseId == hitData.source &&
             ActorCombatValues::AttackSwingsHand(*attack, hand));
        }
        if (!held) {
          spdlog::info("ActionListener::OnHit {:x} - attack {} swings no "
                       "hand that holds {:x}; no damage",
                       aggressor->GetFormId(), attack->event,
                       hitData.source);
          return;
        }
      }
    }
    OnWeaponHit(aggressor, targetRef, hitData, isUnarmed);
    return;
  }

  // THORNSWOOD (Thornswood #6489). A hit with a weapon the server's
  // equipment record does not list does no damage. Said at info, with what
  // the record lists, because "axe blows do no damage" could not be told
  // apart from anything else while this was a debug line no server writes.
  std::string worn;
  for (const auto& entry : equipment.inv.entries) {
    if (entry.GetWorn() != Inventory::Worn::None) {
      worn += fmt::format("{}{:x}", worn.empty() ? "" : ",", entry.baseId);
    }
  }
  spdlog::info("ActionListener::OnHit {:x} - hit on {:x} with {:x} refused: "
               "not in the equipment record (worn: {}), in the pack: {}",
               hitData.aggressor, hitData.target, hitData.source,
               worn.empty() ? "nothing" : worn,
               aggressor->GetInventory().HasItem(hitData.source) ? "yes"
                                                                 : "no");
}

void ActionListener::OnUpdateAnimVariables(
  const RawMessageData& rawMsgData, const UpdateAnimVariablesMessage& msg)
{
  const MpActor* myActor = partOne.serverState.ActorByUser(rawMsgData.userId);
  if (!myActor) {
    throw std::runtime_error("Unable to change values without Actor attached");
  }

  auto form = partOne.worldState.LookupFormByIdNoLoad(msg.data.actorRemoteId);
  auto actor = form ? form->AsActor() : nullptr;
  if (!actor) {
    return;
  }
  SendToNeighbours(actor->GetIdx(), rawMsgData);
}

namespace {
struct SelfHealingRate
{
  float health = 0.f;
  float magicka = 0.f;
};

SelfHealingRate GetSelfHealingRate(const espm::LookupResult& lookup,
                                  const MpActor& caster)
{
  auto* world = caster.GetParent();
  const auto* spell = espm::Convert<espm::SPEL>(lookup.rec);
  if (!spell) {
    return {};
  }
  const auto spellData = spell->GetData(world->GetEspmCache());
  if (!spellData.spellItem ||
      spellData.spellItem->type != espm::SPEL::SpellType::Spell ||
      spellData.spellItem->delivery != espm::SPEL::Delivery::Self ||
      spellData.spellItem->castType != espm::SPEL::CastType::Concentration) {
    return {};
  }

  float rate = 0.f;
  for (const auto& effect : lookup.GetGlobalEffects(world->GetEspmCache())) {
    const auto record = world->GetEspm().GetBrowser().LookupById(effect.effectId);
    const auto* magic = espm::Convert<espm::MGEF>(record.rec);
    if (!magic) {
      continue;
    }
    const auto data = magic->GetData(world->GetEspmCache()).data;
    if (data.primaryAV != espm::ActorValue::Health ||
        data.magicSkill != espm::ActorValue::Restoration ||
        data.effectType != espm::MGEF::EffectType::ValueMod ||
        data.IsFlagSet(espm::MGEF::Flags::Hostile) ||
        data.IsFlagSet(espm::MGEF::Flags::Detrimental)) {
      continue;
    }
    // Thornswood #10532. One with an area is for the others there
    // (SpellValues::HoldStream).
    if (effect.areaOfEffect) {
      continue;
    }
    const float magnitude = PerkEntryPoints::Apply(
      PerkEntryPoints::EntryPoint::kModSpellMagnitude, caster,
      { PerkEntryPoints::Subject::Actor(caster),
        PerkEntryPoints::Subject::Effect(effect.effectId),
        PerkEntryPoints::Subject::Actor(caster) }, effect.magnitude);
    if (std::isfinite(magnitude) && magnitude > 0.f) {
      rate += magnitude;
    }
  }
  return { std::isfinite(rate) ? rate : 0.f,
           spellData.spellItem->spellCost *
             ActorCombatValues::CastCostMult(caster,
                                             espm::ActorValue::Restoration) };
}

void StartBoundWeapon(MpActor& caster, size_t hand,
                      const espm::LookupResult& lookup, float durationMult)
{
  auto& world = *caster.GetParent();
  auto& cache = world.GetEspmCache();
  const auto* spell = espm::Convert<espm::SPEL>(lookup.rec);
  if (!spell) {
    return;
  }
  const auto data = spell->GetData(cache);
  const auto* settings = data.spellItem;
  if (!settings || settings->type != espm::SPEL::SpellType::Spell ||
      settings->castType != espm::SPEL::CastType::FireAndForget ||
      settings->delivery != espm::SPEL::Delivery::Self) {
    return;
  }

  const auto& browser = world.GetEspm().GetBrowser();
  for (const auto& effect : data.effects) {
    const auto* item = effect.effectItem;
    if (!item || !item->duration || !effect.validConditions) {
      continue;
    }
    const auto magicLookup =
      browser.LookupById(lookup.ToGlobalId(effect.effectFormId));
    const auto* magic = espm::Convert<espm::MGEF>(magicLookup.rec);
    if (!magic) {
      continue;
    }
    const auto magicData = magic->GetData(cache);
    if (magicData.data.effectType != espm::MGEF::EffectType::BoundWeapon ||
        !magicData.associatedFormId ||
        !PerkEntryPoints::SelfEffectConditionsHold(caster, lookup,
                                                  effect.conditions)) {
      continue;
    }
    const auto weaponId = magicLookup.ToGlobalId(magicData.associatedFormId);
    const auto* weapon =
      espm::Convert<espm::WEAP>(browser.LookupById(weaponId).rec);
    if (!weapon) {
      continue;
    }
    const auto* weaponData = weapon->GetData(cache).weapDNAM;
    if (!weaponData) {
      continue;
    }
    const auto duration = std::chrono::milliseconds(static_cast<int64_t>(
      durationMult * static_cast<double>(item->duration) * 1000));
    // Skyrim equips two-handed weapons and bows in the right hand.
    if (weaponData->animType == espm::WEAP::AnimType::TwoHandSword ||
        weaponData->animType == espm::WEAP::AnimType::TwoHandAxe ||
        weaponData->animType == espm::WEAP::AnimType::Bow) {
      hand = 1;
    }
    if (world.equipItemAttemptEnabled) {
      const auto held = world.LookupFormByIdNoLoad(caster.GetFormId());
      const auto identity = caster.GetRuntimeIdentity();
      EquipItemAttemptEvent attempt(&caster, weaponId);
      if (held.get() != &caster || !attempt.Fire(&world) ||
          !caster.HasRuntimeIdentity(identity)) {
        return;
      }
    }
    caster.StartBoundWeapon(hand, weaponId, world.GetTimerNow() + duration);
    return;
  }
}

// THORNSWOOD (Thornswood #9672). The perks a self-cast spell's effects give
// the caster while they last (MGEF DATA's perk to apply), kept on the caster
// from this cast the server checked, so the server can do what the perk does
// where it decides: Odin's Ondusi's Opening and Unhinging give a perk whose
// Activate entry opens a lock of Apprentice or Adept level or lower, and
// MpObjectReference::OpenLock asks for it. Before this the server heard only
// that the lock opened in the person's game, and refused it for want of a
// lockpick.
void GiveSpellPerks(MpActor& caster, const espm::LookupResult& lookup,
                    float durationMult)
{
  auto& world = *caster.GetParent();
  auto& cache = world.GetEspmCache();
  const auto cast = SpellLanding::ReadHandCast(lookup, cache);
  if (!cast || cast->castType != espm::SPEL::CastType::FireAndForget ||
      cast->delivery != espm::SPEL::Delivery::Self) {
    return;
  }

  const auto& browser = world.GetEspm().GetBrowser();
  for (const auto& effect : cast->effects) {
    const auto* item = effect.effectItem;
    if (!item || !item->duration || !effect.validConditions) {
      continue;
    }
    const auto magicLookup =
      browser.LookupById(lookup.ToGlobalId(effect.effectFormId));
    const auto* magic = espm::Convert<espm::MGEF>(magicLookup.rec);
    if (!magic) {
      continue;
    }
    const auto perkToApply = magic->GetData(cache).perkToApply;
    if (!perkToApply ||
        !PerkEntryPoints::SelfEffectConditionsHold(caster, lookup,
                                                   effect.conditions)) {
      continue;
    }
    const auto duration = std::chrono::milliseconds(static_cast<int64_t>(
      durationMult * static_cast<double>(item->duration) * 1000));
    caster.GiveSpellPerk(magicLookup.ToGlobalId(perkToApply),
                         world.GetTimerNow() + duration);
  }
}

// THORNSWOOD (Thornswood #9889). A spell cast at somebody else is kept until
// it lands (MpActor::RecordSpellInFlight), when one of its effects has a
// script of its own, changes a value or holds somebody. It is in the air for
// as long as the slowest of its effects' projectiles needs to fly its whole
// range.
void KeepSpellInFlight(MpActor& caster, const espm::LookupResult& lookup,
                       float durationMult, size_t hand)
{
  auto& world = *caster.GetParent();
  auto& cache = world.GetEspmCache();
  const auto cast = SpellLanding::ReadHandCast(lookup, cache);
  if (!cast || cast->castType == espm::SPEL::CastType::ConstantEffect) {
    return;
  }
  const bool onSelf = cast->delivery == espm::SPEL::Delivery::Self;

  const auto& browser = world.GetEspm().GetBrowser();
  bool landsWithHit = false;
  float flightSeconds = 0.f;
  for (const auto& effect : cast->effects) {
    const auto effectId = lookup.ToGlobalId(effect.effectFormId);
    const auto magicLookup = browser.LookupById(effectId);
    const auto* magic = espm::Convert<espm::MGEF>(magicLookup.rec);
    if (!magic) {
      continue;
    }
    const auto magicData = magic->GetData(cache);
    // One cast on oneself reaches others only with an area (Blizzard).
    landsWithHit = landsWithHit ||
      ((magicData.data.effectType == espm::MGEF::EffectType::Banish ||
        SpellValues::ChangesValue(magicData.data) ||
        SpellHolds::KindOf(magicData.data) ||
        world.GetMagicEffectScripts().CanRunWhole(effectId)) &&
       (!onSelf || (effect.effectItem && effect.effectItem->areaOfEffect)));
    if (!magicData.projectile) {
      continue;
    }
    const auto* projectile = espm::Convert<espm::PROJ>(
      browser.LookupById(magicLookup.ToGlobalId(magicData.projectile)).rec);
    if (!projectile) {
      continue;
    }
    const auto flight = projectile->GetData(cache);
    if (flight.speed > 0.f && std::isfinite(flight.range / flight.speed)) {
      flightSeconds = std::max(flightSeconds, flight.range / flight.speed);
    }
  }
  // Thornswood #10535. A ward is a stream too: it stands while it is held.
  const bool isWard = SpellWards::IsWard(lookup, caster);
  // Thornswood #10537. A scroll is gone once it is cast, so its cast is all
  // that says its hits are its caster's. So it is for a server NPC's spell,
  // whose hit is told by whoever it hit (Thornswood #10536), and for a
  // staff's, which its charge paid for (Thornswood #10579).
  const bool isStaff = lookup.rec->GetType() == espm::ENCH::kType;
  if (!landsWithHit && !isWard && !isStaff && !caster.IsServerControlled() &&
      lookup.rec->GetType() != espm::SCRL::kType) {
    return;
  }
  const auto now = world.GetTimerNow();
  const auto spellId = lookup.ToGlobalId(lookup.rec->GetId());
  const std::chrono::milliseconds flight(
    static_cast<int64_t>(flightSeconds * 1000.f));
  if (cast->castType == espm::SPEL::CastType::Concentration) {
    if (const auto streamId =
          caster.BeginSpellStream(hand, spellId, durationMult, flight)) {
      SpellValues::HoldStream(caster, hand, *streamId, lookup);
      if (isStaff) {
        WeaponCharge::CountStream(caster, hand, *streamId);
      }
      if (isWard) {
        SpellWards::Raise(caster, hand, *streamId, lookup);
      }
    }
  } else {
    caster.RecordSpellInFlight(spellId, durationMult, now + flight, now);
  }
}

// THORNSWOOD (Thornswood #9889). A spell that hit an actor does to it what
// its effects say (SpellEffects::Land).
//
// Which effects land is the server's answer, not the client's: each one's
// conditions, the spell's and the magic effect's own, and the level of the
// one it hits. They land in the spell's order, because a later one may ask
// what an earlier one did (Simulacrum's asks for the keyword of the effect
// that tried the level).
void LandSpellEffects(MpActor& caster, MpActor& target, uint32_t spellId,
                      const std::function<bool()>& bothStillHere)
{
  auto& world = *caster.GetParent();
  if (!world.HasEspm()) {
    return;
  }
  const auto durationMult =
    caster.TakeSpellLanding(spellId, target.GetFormId(), world.GetTimerNow());
  if (!durationMult) {
    return;
  }
  const auto lookup = world.GetEspm().GetBrowser().LookupById(spellId);
  const auto cast = SpellLanding::ReadHandCast(lookup, world.GetEspmCache());
  if (!cast) {
    return;
  }

  SpellEffects::Cast how;
  how.spellId = spellId;
  how.durationMult = *durationMult;
  how.streamed = cast->castType == espm::SPEL::CastType::Concentration;
  how.bothStillHere = bothStillHere;
  PerkEntryPoints::Landed landed;
  for (const auto& effect : cast->effects) {
    if (!SpellLanding::Lands(caster, target, lookup, effect, landed)) {
      continue;
    }
    const auto effectId = lookup.ToGlobalId(effect.effectFormId);
    SpellLanding::Note(world, effectId, landed);
    // What a spell cast on oneself gives those around, it gave them at the
    // cast (SpellValues::CastOnSelf).
    if (cast->delivery == espm::SPEL::Delivery::Self &&
        !espm::GetData<espm::MGEF>(effectId, &world)
           .data.IsFlagSet(espm::MGEF::Flags::Hostile)) {
      continue;
    }
    if (!SpellEffects::Land(caster, target, how, effectId,
                            *effect.effectItem)) {
      return;
    }
  }
}

}

void ActionListener::OnSpellCast(const RawMessageData& rawMsgData,
                                 const SpellCastMessage& msg)
{
  MpActor* myActor = partOne.serverState.ActorByUser(rawMsgData.userId);

  if (!myActor) {
    throw std::runtime_error("Unable to change values without Actor attached");
  }

  MpActor* caster = nullptr;

  SpellCastData spellCastData = msg.data;

  if (spellCastData.caster == 0x14 ||
      spellCastData.caster == myActor->GetFormId()) {
    caster = myActor;
    spellCastData.caster = caster->GetFormId();
  } else {
    caster = &partOne.worldState.GetFormAt<MpActor>(spellCastData.caster);
    if (caster->IsServerControlled()) {
      partOne.SendHostStop(rawMsgData.userId, *caster);
      return;
    }
    const auto it = partOne.worldState.hosters.find(spellCastData.caster);

    if (it == partOne.worldState.hosters.end() ||
        it->second != myActor->GetFormId()) {
      spdlog::error(
        "SendToNeighbours - No permission to send OnSpellCast with "
        "caster actor {:x}",
        caster->GetFormId());
      return;
    }
  }

  if (spellCastData.target == 0x14) {
    spellCastData.target = myActor->GetFormId();
  }

  SpellCastMessage forwarded;
  forwarded.data = msg.data;
  forwarded.data.durationMult.reset();
  const bool ownHand = caster == myActor &&
    (spellCastData.castingSource == SpellType::Left ||
     spellCastData.castingSource == SpellType::Right);
  // The sender has already been checked against this caster. A stop should
  // still reach neighbours if the spell was unequipped or the caster died.
  if (spellCastData.interruptCast) {
    if (spellCastData.castingSource < 0 || spellCastData.castingSource > 3) {
      return;
    }
    if (ownHand) {
      const bool isStaffs =
        caster->GetSpellStreamStaff(spellCastData.castingSource) != 0;
      caster->EndSelfHealing(spellCastData.castingSource, spellCastData.spell,
                             partOne.worldState.GetTimerNow());
      caster->EndSpellStream(spellCastData.castingSource,
                             partOne.worldState.GetTimerNow());
      // Thornswood #10579. Their game took its own cost off the staff.
      if (isStaffs) {
        WeaponCharge::Tell(*caster, spellCastData.castingSource);
      }
    }
    // Thornswood #8550. Sent once and never again, so it goes reliable and
    // in order behind its cast: relayed unreliably, a dropped stop left a
    // concentration stream (Flames, Frostbite) running on that screen after
    // the caster let go, and a stop could overtake its own start.
    SendToNeighbours(myActor->idx, rawMsgData.userId, forwarded, true);
    return;
  }

  if (!partOne.mounts.CanAttack(*caster)) return;

  if (caster->IsDead()) {
    spdlog::info(fmt::format("{:x} actor is dead and can't spell cast. "
                             "requesting respawn in order to fix death state",
                             caster->GetFormId()));
    caster->RespawnWithDelay(true);
    return;
  }

  // Thornswood #10534.
  if (caster->IsFrozen()) {
    spdlog::info("ActionListener::OnSpellCast {:x} - frozen, spell {:x} "
                 "refused",
                 caster->GetFormId(), spellCastData.spell);
    return;
  }

  const auto equipment = caster->GetEquipment();

  const auto spell =
    partOne.worldState.GetEspm().GetBrowser().LookupById(spellCastData.spell);

  // THORNSWOOD PATCH (Thornswood #9538). A staff casts the enchantment of
  // the staff in the hand that casts it, never a spell of the caster's own,
  // so it is checked against that hand and not the spell list, the spell
  // slots or the robe. Before this no staff cast reached the server at all
  // (the platform dropped it), so nothing a cast does, a summon among them,
  // followed one.
  const bool staffCast = ownHand &&
    IsHeldStaffEnchantment(
      *caster, spellCastData.castingSource == SpellType::Left ? 0 : 1, spell);

  // THORNSWOOD (Thornswood #10579). A cast takes its cost off the staff's
  // charge, and an empty staff casts nothing. Until this a staff cast for
  // ever. A stream the hand holds already is paid for as it is held.
  if (staffCast &&
      !caster->IsStreamingSpell(spellCastData.castingSource,
                                spellCastData.spell)) {
    const size_t hand = spellCastData.castingSource;
    const bool isPaid = WeaponCharge::SpendOnCast(*caster, hand);
    WeaponCharge::Tell(*caster, hand);
    if (!isPaid) {
      spdlog::info("ActionListener::OnSpellCast {:x} - the staff of {:x} has "
                   "too little charge",
                   caster->GetFormId(), spellCastData.spell);
      return;
    }
  }

  // THORNSWOOD (Thornswood #10537). A scroll is the item itself: it needs no
  // spell known and no robe, only the scroll in a hand and in the pack.
  const bool isScroll =
    spell.rec && spell.rec->GetType() == espm::SCRL::kType;
  if (isScroll &&
      (!ownHand || !caster->HoldsScroll(spellCastData.spell) ||
       caster->GetInventory().GetItemCount(spellCastData.spell) == 0)) {
    spdlog::info("ActionListener::OnSpellCast {:x} - scroll {:x} is not in "
                 "their hand and pack",
                 caster->GetFormId(), spellCastData.spell);
    return;
  }
  // Neither is a spell of the caster's own.
  const bool itemCast = staffCast || isScroll;

  // A profession change can revoke a spell that remains in hand. Enforce
  // the current authoritative set even when legacy equipment checks are off.
  if (!itemCast && caster->HasAuthoritativeSpellList() &&
      !caster->IsSpellLearned(spellCastData.spell)) {
    spdlog::warn("ActionListener::OnSpellCast {:x} - spell {:x} is not active",
                 caster->GetFormId(), spellCastData.spell);
    return;
  }

  if (!itemCast && equipment.IsSpellEquipped(spellCastData.spell) == false) {
    spdlog::info("ActionListener::OnSpellCast - spell {0:x} not "
                 "found in equipment",
                 spellCastData.spell);
    return;
  }

  if (!itemCast && caster == myActor &&
      !SpellcastingRobes::CanCast(spell, equipment,
                                  partOne.worldState.GetSpellcastingRobesFor(
                                    caster->GetFormId()),
                                  ownHand)) {
    return;
  }

  // THORNSWOOD PATCH (Thornswood #2848). Neighbours get the cast as the
  // client sent it, but with how long its effects hold decided here: the
  // onSpellCast listeners' answer, the game's own unless one agrees to more
  // (SpellCastEvent.h). The caster's own machine already gave its own
  // effects what it asked for.

  // Thornswood #10550. Before what this one does: it may be Invisibility.
  caster->EndSpellHold(SpellHolds::Kind::Invisible);

  SpellCastEvent spellCastEvent(caster, spellCastData.spell,
                                msg.data.durationMult.value_or(1.f));
  spellCastEvent.Fire(&partOne.worldState);

  forwarded.data.durationMult = spellCastEvent.GetDurationMult();
  // Thornswood #8550. Reliable and ordered, like its stop above.
  SendToNeighbours(myActor->idx, rawMsgData.userId, forwarded, true);

  if (ownHand &&
      !caster->IsStreamingSpell(spellCastData.castingSource,
                                spellCastData.spell)) {
    // What the hand streamed ends as it casts anew.
    caster->EndSpellStream(spellCastData.castingSource,
                           partOne.worldState.GetTimerNow());
  }

  if (isScroll) {
    // Its game has used it up already.
    caster->RemoveItems(caster->GetInventory().ResolveRemoval(
                          { Inventory::Entry(spellCastData.spell, 1) }),
                        nullptr);
    GiveSpellPerks(*caster, spell, spellCastEvent.GetDurationMult());
  }

  const auto equipped = spellCastData.castingSource == SpellType::Left
    ? equipment.leftSpell
    : equipment.rightSpell;
  if (ownHand && equipped == spellCastData.spell &&
      caster->IsSpellLearned(spellCastData.spell)) {
    StartBoundWeapon(*caster, spellCastData.castingSource, spell,
                     spellCastEvent.GetDurationMult());
    GiveSpellPerks(*caster, spell, spellCastEvent.GetDurationMult());
  }
  // A staff's enchantment runs its scripts as a spell does.
  if (itemCast ||
      (ownHand && equipped == spellCastData.spell &&
       caster->IsSpellLearned(spellCastData.spell))) {
    KeepSpellInFlight(*caster, spell, spellCastEvent.GetDurationMult(),
                      spellCastData.castingSource);
    SpellValues::CastOnSelf(*caster, spell, spellCastEvent.GetDurationMult());
  }
  // The current cast began on the client before its strain price was updated.
  const bool canHeal = ownHand && equipped == spellCastData.spell &&
    caster->IsSpellLearned(spellCastData.spell) &&
    !SpellValues::IsRestorationRefused(*caster) &&
    !caster->IsRisen();
  const auto healing = canHeal ? GetSelfHealingRate(spell, *caster)
                              : SelfHealingRate{};
  const std::array<VarValue, 1> args{
    VarValue(std::make_shared<EspmGameObject>(spell))
  };
  caster->SendPapyrusEvent("OnSpellCast", args.data(), args.size());

  if (ownHand) {
    const auto now = partOne.worldState.GetTimerNow();
    if (healing.health > 0.f &&
        !SpellValues::IsRestorationRefused(*caster) &&
        (healing.magicka == 0.f ||
         caster->GetActorValues().magickaPercentage > 0.f)) {
      caster->BeginSelfHealing(spellCastData.castingSource, spellCastData.spell,
                              healing.health, healing.magicka, now);
    } else {
      caster->EndSelfHealing(spellCastData.castingSource, 0, now);
    }
  }

  const auto targetRef = std::dynamic_pointer_cast<MpObjectReference>(
    partOne.worldState.LookupFormById(spellCastData.target));

  if (!targetRef) {
    spdlog::info(
      "ActionListener::OnSpellCast - MpObjectReference not found for "
      "spellCastData.target {:x}",
      spellCastData.target);
    return;
  }

  // TODO: apply magic effects if this is not a fireball-like spell.
  // Previous attempt was not successful, so it was deleted.
}

/*
  THORNSWOOD (Thornswood #10536). A server NPC casts one of its own spells.

  Until 28 Dec 2026 the server had no way to have an NPC cast: a warlock, a
  Falmer shaman and a flame atronach all walked up to whoever they fought and
  hit them.

  A cast is played as a person's is. The NPC's own graph gets the event the
  game's idles send it as it begins to charge the spell, as it is charged and
  as it lets go (ServerNpcSpells::AnimationsOf), and every game near then
  casts the spell from its own copy of the NPC, at its own copy of the
  target, from the same message a person's cast comes in.

  Whom it hits is told as an arrow's hit is (ServerNpcShoot): a person's own
  game shows the spell fly past the walls and the people there, and they may
  step out of its way or raise a ward; that game reports the hit, and it
  counts once for each cast that is theirs to be hit by (HasSpellLanding).
  Another NPC has no game of its own, so the server lands it there after the
  time it takes to fly. What the hit does is worked out as for any spell.
*/
uint32_t ActionListener::ServerNpcCast(uint32_t casterId, uint32_t targetId,
                                       uint32_t spellId, float seconds)
{
  auto& world = partOne.worldState;
  auto casterForm = world.LookupFormByIdNoLoad(casterId);
  auto targetForm = world.LookupFormByIdNoLoad(targetId);
  auto caster = casterForm ? casterForm->AsActor() : nullptr;
  auto target = targetForm ? targetForm->AsActor() : nullptr;
  const bool onSelf = caster == target;
  if (!CanServerNpcAct(caster) ||
      (!onSelf && !CanServerNpcStrike(caster, target))) {
    return 0;
  }
  const auto spells = ServerNpcSpells::Of(*caster);
  const auto spell =
    std::find_if(spells.begin(), spells.end(),
                 [&](const auto& known) { return known.spellId == spellId; });
  if (spell == spells.end() || onSelf != (spell->range == 0.f) ||
      (spell->isHeld && !(std::isfinite(seconds) && seconds > 0.f)) ||
      (!onSelf &&
       !((target->GetPos() - caster->GetPos()).Length() <= spell->range))) {
    return 0;
  }
  const auto toCount = [](std::chrono::milliseconds ms) {
    return static_cast<uint32_t>(std::max<int64_t>(1, ms.count()));
  };
  using std::chrono::duration_cast;
  using std::chrono::milliseconds;

  const auto now = world.GetTimerNow();
  if (now < caster->GetServerSwingEnd()) {
    return toCount(
      duration_cast<milliseconds>(caster->GetServerSwingEnd() - now));
  }

  // The spell comes into the hand first, and the weapon there goes away.
  if (!spell->isStaff) {
    Equipment equipment = caster->GetEquipment();
    auto& inHand =
      spell->hand == 0 ? equipment.leftSpell : equipment.rightSpell;
    if (inHand != spell->spellId) {
      const auto worn =
        spell->hand == 0 ? Inventory::Worn::Left : Inventory::Worn::Right;
      std::erase_if(equipment.inv.entries, [&](const auto& entry) {
        return entry.GetWorn() == worn &&
          espm::GetRecordType(entry.baseId, &world) == espm::WEAP::kType;
      });
      inHand = spell->spellId;
      ++equipment.numChanges;
      caster->SetEquipment(equipment);
      caster->PublishEquipment();
      if (caster->IsWeaponDrawn()) {
        // Every game has it in the copy's hand before the cast begins.
        constexpr milliseconds kSpellInHand{ 500 };
        caster->BeginServerSwing(now + kSpellInHand, now + kSpellInHand);
        return toCount(kSpellInHand);
      }
    }
  }
  // As a bow (ServerNpcShoot): the hands have to be up before any game plays
  // the cast.
  constexpr milliseconds kInHands{ 1500 };
  const auto steadyNow = std::chrono::steady_clock::now();
  if (!caster->IsWeaponDrawn()) {
    caster->DrawServerWeapon(steadyNow);
    return toCount(kInHands);
  }
  const auto sinceDrawn =
    duration_cast<milliseconds>(steadyNow - caster->GetServerWeaponDrawnAt());
  if (sinceDrawn < kInHands)
    return toCount(kInHands - sinceDrawn);

  const auto animations = ServerNpcSpells::AnimationsOf(*caster, spell->hand);
  if (!animations)
    return 0;
  caster->SetServerBlocking(false);

  // A creature's own spells say no charging time: the game takes the time
  // its arm needs. The people's novice spells are charged for half a second.
  constexpr float kLeastCharge = 0.5f;
  const auto charged = SecondsToMs(std::max(kLeastCharge, spell->charge));
  // The game's NPCs let a charged spell go at once. The events of being
  // charged and of letting go must reach a game apart, or it plays only the
  // last one it was sent.
  constexpr milliseconds kLetGo{ 200 };
  // The arm comes back.
  constexpr milliseconds kAfter{ 1000 };
  const auto release = spell->isHeld ? charged : charged + kLetGo;
  const auto whole = release +
    (spell->isHeld ? SecondsToMs(seconds) : milliseconds{ 0 }) + kAfter;

  PlayServerNpcEvent(*caster, animations->BeginningOf(*spell));
  ServerNpcCasting casting;
  casting.casterId = casterId;
  casting.casterRuntime = caster->GetRuntimeIdentity();
  casting.swing = caster->BeginServerSwing(now + whole, now + release);
  casting.targetId = targetId;
  casting.targetLife = target->GetRuntimeLifeIdentity();
  casting.spell = *spell;
  casting.seconds = seconds;
  caster->SetServerCast(MpActor::ServerCast{
    casting.swing, spell->hand, spellId, animations->stop, false });
  if (!spell->isHeld) {
    world.SetTimer(charged).Then(
      [this, casting](Viet::Void) { ReadyServerNpcSpell(casting); });
  }
  world.SetTimer(release).Then(
    [this, casting](Viet::Void) { ReleaseServerNpcSpell(casting); });
  return toCount(whole);
}

std::pair<MpActor*, MpActor*> ActionListener::FindServerNpcCast(
  const ServerNpcCasting& casting) const
{
  auto casterForm = partOne.worldState.LookupFormByIdNoLoad(casting.casterId);
  auto targetForm = partOne.worldState.LookupFormByIdNoLoad(casting.targetId);
  auto caster = casterForm ? casterForm->AsActor() : nullptr;
  auto target = targetForm ? targetForm->AsActor() : nullptr;
  if (!caster || !caster->HasRuntimeIdentity(casting.casterRuntime)) {
    return { nullptr, nullptr };
  }
  const bool isThere = target && casting.targetLife &&
    target->GetRuntimeLifeIdentity() == casting.targetLife &&
    (target == caster || CanServerNpcStrike(caster, target));
  return { caster, isThere ? target : nullptr };
}

void ActionListener::PlayServerNpcEvent(MpActor& actor, const char* eventName)
{
  AnimationData animation;
  animation.animEventName = eventName;
  const auto last = actor.GetLastAnimEvent();
  animation.numChanges = last ? last->numChanges + 1 : 1;
  actor.PublishServerAttackAnimation(animation);
}

void ActionListener::ReadyServerNpcSpell(const ServerNpcCasting& casting)
{
  const auto [caster, target] = FindServerNpcCast(casting);
  if (!caster || !caster->IsServerSwingCurrent(casting.swing))
    return;
  if (const auto animations =
        ServerNpcSpells::AnimationsOf(*caster, casting.spell.hand)) {
    PlayServerNpcEvent(*caster, animations->ready);
  }
}

void ActionListener::ReleaseServerNpcSpell(const ServerNpcCasting& casting)
{
  auto& world = partOne.worldState;
  const auto [caster, target] = FindServerNpcCast(casting);
  if (!caster || !caster->IsServerSwingCurrent(casting.swing))
    return;
  const auto animations =
    ServerNpcSpells::AnimationsOf(*caster, casting.spell.hand);
  const auto lookup =
    world.GetEspm().GetBrowser().LookupById(casting.spell.spellId);
  if (!target || !animations || !lookup.rec) {
    // Whom it was for has fallen or left: it lets the spell go out.
    caster->EndServerCast(casting.swing);
    return;
  }
  const HitActorLease lease(*caster, *target);

  if (casting.spell.isHeld) {
    caster->SetServerCast(
      MpActor::ServerCast{ casting.swing, casting.spell.hand,
                           casting.spell.spellId, animations->stop, true });
  } else {
    caster->SetServerCast(std::nullopt);
    PlayServerNpcEvent(*caster, animations->release);
  }

  SpellCastEvent spellCastEvent(caster, casting.spell.spellId, 1.f);
  spellCastEvent.Fire(&world);
  if (!lease.Current() || !caster->IsServerSwingCurrent(casting.swing)) {
    return;
  }

  SpellCastMessage cast;
  cast.data.caster = casting.casterId;
  cast.data.target = casting.targetId;
  cast.data.spell = casting.spell.spellId;
  cast.data.castingSource = static_cast<int32_t>(casting.spell.hand);
  cast.data.durationMult = spellCastEvent.GetDurationMult();
  // No animation variables: each game aims it at its own copy of the target
  // (MagicApi.cpp). The angles are for one that has none.
  if (target != caster) {
    const auto way = target->GetPos() - caster->GetPos();
    cast.data.aimAngle = -std::atan2(way.z, std::hypot(way.x, way.y));
    cast.data.aimHeading = std::atan2(way.x, way.y);
  }
  caster->PublishServerCast(cast);

  const float durationMult = spellCastEvent.GetDurationMult();
  KeepSpellInFlight(*caster, lookup, durationMult, casting.spell.hand);
  SpellValues::CastOnSelf(*caster, lookup, durationMult);
  if (!lease.Current())
    return;

  if (casting.spell.isHeld) {
    world.SetTimer(SecondsToMs(casting.seconds))
      .Then([this, casting](Viet::Void) {
        if (const auto caster = FindServerNpcCast(casting).first) {
          caster->EndServerCast(casting.swing);
        }
      });
    HoldServerNpcStream(casting);
    return;
  }
  const bool isPerson =
    target->IsCreatedAsPlayer() || target->GetProfileId() >= 0;
  if (target == caster || isPerson || casting.spell.speed <= 0.f)
    return;
  const float distance = (target->GetPos() - caster->GetPos()).Length();
  world.SetTimer(SecondsToMs(distance / casting.spell.speed))
    .Then([this, casting](Viet::Void) { LandServerNpcSpell(casting); });
}

// The spell a server NPC holds does its work a second at a time, on the NPC
// itself (Healing) or on the NPC it is held at.
void ActionListener::HoldServerNpcStream(const ServerNpcCasting& casting)
{
  const auto [caster, target] = FindServerNpcCast(casting);
  if (!caster || !target ||
      casting.spell.kind == ServerNpcSpells::Kind::Ward ||
      !caster->IsServerSwingCurrent(casting.swing)) {
    return;
  }
  if (!target->IsCreatedAsPlayer() && target->GetProfileId() < 0) {
    LandServerNpcSpell(casting);
  }
  partOne.worldState.SetTimer(std::chrono::seconds(1))
    .Then([this, casting](Viet::Void) { HoldServerNpcStream(casting); });
}

void ActionListener::LandServerNpcSpell(const ServerNpcCasting& casting)
{
  auto& world = partOne.worldState;
  auto casterForm = world.LookupFormByIdNoLoad(casting.casterId);
  auto targetForm = world.LookupFormByIdNoLoad(casting.targetId);
  auto caster = casterForm ? casterForm->AsActor() : nullptr;
  auto target = targetForm ? targetForm->AsActor() : nullptr;
  if (!caster || !target ||
      !caster->HasRuntimeIdentity(casting.casterRuntime) ||
      target->GetRuntimeLifeIdentity() != casting.targetLife ||
      target->IsDead() || target->IsDisabled() ||
      caster->GetCellOrWorld() != target->GetCellOrWorld() ||
      !caster->HasSpellLanding(casting.spell.spellId, casting.targetId,
                               world.GetTimerNow())) {
    return;
  }
  if (caster == target) {
    SpellValues::HoldOnSelf(
      *caster, world.GetEspm().GetBrowser().LookupById(casting.spell.spellId));
    return;
  }
  if (casting.spell.isHeld &&
      !((target->GetPos() - caster->GetPos()).Length() <=
        casting.spell.range)) {
    return;
  }
  HitData hit{};
  hit.aggressor = casting.casterId;
  hit.target = casting.targetId;
  hit.source = casting.spell.spellId;
  OnSpellHit(caster, target, hit);
}

// A person's game reports that a server NPC's spell hit them. The server
// takes it from the one who was hit, only of a spell the NPC cast, and once
// for each cast. False when it was no such spell.
bool ActionListener::TakeServerNpcSpellHit(MpActor& aggressor,
                                           MpActor& reporter,
                                           const HitData& reported)
{
  if ((reported.target != 0x14 && reported.target != reporter.GetFormId()) ||
      reporter.IsDead() ||
      aggressor.GetCellOrWorld() != reporter.GetCellOrWorld() ||
      !aggressor.HasSpellLanding(reported.source, reporter.GetFormId(),
                                 partOne.worldState.GetTimerNow())) {
    return false;
  }
  HitData hit{};
  hit.aggressor = aggressor.GetFormId();
  hit.target = reporter.GetFormId();
  hit.source = reported.source;
  OnSpellHit(&aggressor, &reporter, hit);
  return true;
}

void ActionListener::OnUnknown(const RawMessageData& rawMsgData)
{
  spdlog::warn("ActionListener::OnUnknown - Got unhandled message");
}

void ActionListener::OnSpellHit(MpActor* aggressor,
                                MpObjectReference* targetRef,
                                const HitData& hitData)
{
  auto* targetActorPtr = targetRef ? targetRef->AsActor() : nullptr;
  if (!targetActorPtr) {
    SendPapyrusOnHitEvent(aggressor, targetRef, hitData);
    return; // Not an actor, damage calculation is not needed
  }
  const HitActorLease lease(*aggressor, *targetActorPtr);
  if (!lease.Current()) return;
  SendPapyrusOnHitEvent(aggressor, targetRef, hitData);
  if (!lease.Current()) return;

  SpellCastData spellCastData{ aggressor->GetFormId(),
                               targetActorPtr->GetFormId(),
                               hitData.source,
                               false,
                               false,
                               SpellType::Left };

  float damage =
    partOne.CalculateDamage(*aggressor, *targetActorPtr, spellCastData);
  damage = damage <= 0.f ? 0.f : damage;

  // Thornswood #10535. The ward its target holds in front stops it first.
  const auto met = ShouldBeBlocked(*aggressor, *targetActorPtr)
    ? SpellWards::Meet(*aggressor, *targetActorPtr, hitData.source, damage)
    : std::nullopt;
  const auto sayMet = [&] {
    WardHitEvent(targetActorPtr->GetFormId(), aggressor->GetFormId(),
                 hitData.source, met->stopped, met->left)
      .Fire(&partOne.worldState);
  };
  if (met) {
    targetActorPtr->RecordServerCombatTarget(aggressor->GetFormId());
    if (!met->Broke()) {
      // Its cast has landed, on the ward.
      static_cast<void>(aggressor->TakeSpellLanding(
        hitData.source, targetActorPtr->GetFormId(),
        partOne.worldState.GetTimerNow()));
      sayMet();
      return;
    }
    damage = met->damage;
  }

  BlowEvent::Kind kind;
  kind.spell = true;
  damage = AskOnBlow(partOne.worldState, *targetActorPtr, *aggressor,
                     hitData.source, { damage, 0.f }, kind);
  if (!lease.Current()) return;

  // Read after the event: its listener may have written the target's values.
  auto targetActorValues = targetActorPtr->GetChangeForm().actorValues;
  const auto previousHealth = targetActorValues.healthPercentage;

  targetActorValues.healthPercentage = CalculateCurrentHealthPercentage(
    *targetActorPtr, damage, targetActorValues.healthPercentage, nullptr);
  // A staff mode changes the result of a valid damaging hit, never its
  // ownership, range or equipment checks, nor a healing/zero-damage spell.
  if (damage > 0.f && aggressor->IsGodMode())
    targetActorValues.healthPercentage = 0.f;

  static const auto kHealthAvFilter =
    std::vector<espm::ActorValue>{ espm::ActorValue::Health };

  targetActorPtr->NetSetPercentages(targetActorValues, aggressor,
                                    kHealthAvFilter);
  if (!lease.Current()) return;
  if (damage > 0 && targetActorValues.healthPercentage < previousHealth) {
    targetActorPtr->RecordServerCombatTarget(aggressor->GetFormId());
  }

  spdlog::info("OnSpellHit - Target {0:x} is hit by {1:x} spell on {2} "
               "damage. By caster: {3:x})",
               spellCastData.target, spellCastData.spell, damage,
               spellCastData.caster);

  LandSpellEffects(*aggressor, *targetActorPtr, hitData.source,
                   [&] { return lease.Current(); });
  if (met && lease.Current() && !targetActorPtr->IsDead()) {
    sayMet();
  }
}

void ActionListener::OnWeaponHit(MpActor* aggressor,
                                 MpObjectReference* targetRef, HitData hitData,
                                 [[maybe_unused]] bool isUnarmed,
                                 bool pacedByServer)
{
  const auto currentHitTime = std::chrono::steady_clock::now();
  auto* targetActorPtr = targetRef ? targetRef->AsActor() : nullptr;
  if (!targetActorPtr) {
    if (!aggressor || !targetRef) return;
    // THORNSWOOD (Thornswood #8582). A destructible object takes the hit's
    // damage (a hanging oil lamp an arrow breaks). Both are held: the OnHit
    // event runs scripts, which may delete either.
    const auto heldAggressor =
      partOne.worldState.LookupFormById(aggressor->GetFormId());
    const auto heldTarget =
      partOne.worldState.LookupFormById(targetRef->GetFormId());
    if (heldAggressor.get() != aggressor || heldTarget.get() != targetRef) {
      return;
    }
    SendPapyrusOnHitEvent(aggressor, targetRef, hitData);
    if (partOne.worldState.LookupFormById(targetRef->GetFormId()).get() !=
        targetRef) {
      return;
    }
    const float damage =
      DestructionDamageOfHit(*aggressor, hitData, &partOne.worldState);
    if (damage > 0.f) {
      targetRef->SetActorCause(aggressor->GetFormId());
      targetRef->DamageObject(damage, Destruction::DamageKind::External);
    }
    return;
  }
  const HitActorLease lease(*aggressor, *targetActorPtr);
  if (!lease.Current()) return;
  if (IsHitBlockedByServer(*aggressor, *targetActorPtr, hitData)) {
    hitData.isHitBlocked = true;
    // THORNSWOOD: a person's block raised just in time. An arrow is blocked
    // here only by a shield, so a weapon never stops one this way.
    hitData.isPerfectBlock = targetActorPtr->IsCreatedAsPlayer() &&
      targetActorPtr->IsBlockJustRaised();
  }
  SendPapyrusOnHitEvent(aggressor, targetRef, hitData);
  if (!lease.Current()) return;

  auto& targetActor = *targetActorPtr;
  if (!pacedByServer) {
    hitData.shotPower = ShotPowerOf(*aggressor, targetActor, hitData);
  }

  const size_t hand = PickHitHand(*aggressor, hitData);
  const auto lastHitTimeAnyTarget =
    aggressor->GetLastHitTime(std::nullopt, hand);
  const std::chrono::duration<float> timePassedAnyTarget =
    currentHitTime - lastHitTimeAnyTarget;

  constexpr float kSplashTimeWindow = 0.1f;
  constexpr size_t kMaxSplashTargets = 4;

  // Splash attack detection. Non-vanilla feature, fixes anticheat-vs-mod
  // issues
  const bool isSplash = timePassedAnyTarget.count() < kSplashTimeWindow;

  // Thornswood #8986. A server NPC's blow is timed by the server from the
  // attack its race plays: no client claims it, and a combo's second blow
  // (a frostbite spider's Attack_ComboChop strikes at 0.6 s and 0.97 s) is
  // closer to the first than a client's swing may be.
  if (!pacedByServer && isSplash) {
    spdlog::info("Splash attack detected from aggressor {:x} to target {:x}",
                 aggressor->GetFormId(), targetActor.GetFormId());

    // Check if THIS specific target was hit recently
    auto lastHitSpecific =
      aggressor->GetLastHitTime(targetActor.GetFormId(), hand);
    std::chrono::duration<float> timeSinceSpecific =
      currentHitTime - lastHitSpecific;

    // If the specific target was hit faster than the splash window
    if (timeSinceSpecific.count() < kSplashTimeWindow) {
      spdlog::warn("Splash attack from {:x} to {:x} ignored, target hit "
                   "too recently",
                   aggressor->GetFormId(), targetActor.GetFormId());
      return;
    }

    if (aggressor->CountRecentHits(
          std::chrono::duration<float>(kSplashTimeWindow), hand) >=
        kMaxSplashTargets) {
      spdlog::warn("Splash attack from {:x} to {:x} ignored, too many "
                   "targets hit recently",
                   aggressor->GetFormId(), targetActor.GetFormId());
      return;
    }
  } else if (!pacedByServer &&
             !CanHit(*aggressor, hitData, timePassedAnyTarget)) {
    // Thornswood #8650. A line the servers keep: until 28 Dec 2026 this was a
    // debug line, so nobody could count the swings that came to nothing.
    spdlog::info("weapon hit refused as too fast: {:x} hit {:x} (base {:x}) "
                 "with {:x}{}{}, {:.2f} s after the last, needs {:.2f} s",
                 aggressor->GetFormId(), hitData.target,
                 targetActor.GetBaseId(), hitData.source,
                 hitData.isPowerAttack ? ", power" : "",
                 hitData.isBashAttack ? ", bash" : "",
                 timePassedAnyTarget.count(),
                 SecondsBetweenBlows(*aggressor, hitData));
    return;
  }

  BlowDamage blow = partOne.CalculateBlow(*aggressor, targetActor, hitData);
  blow.landed = blow.landed < 0.f ? 0.f : blow.landed;
  BlowEvent::Kind kind;
  kind.power = hitData.isPowerAttack;
  kind.bash = hitData.isBashAttack;
  kind.sneak = hitData.isSneakAttack;
  kind.blocked = hitData.isHitBlocked;
  kind.perfect = hitData.isPerfectBlock;
  kind.gallop = partOne.mounts.IsGalloping(aggressor->GetFormId());
  float damage = AskOnBlow(partOne.worldState, targetActor, *aggressor,
                           hitData.source, blow, kind);
  if (!lease.Current()) return;

  // THORNSWOOD (Thornswood #10528, #10529). What is on the weapon lands with
  // a blow that hurts: its enchantment and the poison on its blade. A blow
  // that was stopped whole wipes the poison off all the same, as the game
  // does; a bash strikes with the grip or the shield, and does neither.
  const auto weapon =
    hitData.isBashAttack ? std::nullopt : aggressor->GetEquippedWeapon()[hand];
  if (weapon && weapon->baseId == hitData.source) {
    std::vector<WeaponMagic::Landing> enchantment, poison;
    if (damage > 0.f) {
      if (aggressor->CanHarm(targetActor) &&
          WeaponCharge::SpendOnBlow(*aggressor, hand)) {
        enchantment =
          WeaponMagic::OfEnchantment(*aggressor, targetActor, *weapon);
      }
      poison = WeaponMagic::OfPoison(*aggressor, targetActor, *weapon);
    }
    WeaponMagic::SpendPoison(*aggressor, hand);
    WeaponCharge::Tell(*aggressor, hand);

    BlowEvent::Kind magic;
    magic.spell = true;
    for (const float onTop :
         { WeaponMagic::EnchantmentDamage(*aggressor, targetActor,
                                          enchantment),
           WeaponMagic::PoisonDamage(*aggressor, targetActor, poison) }) {
      damage += AskOnBlow(partOne.worldState, targetActor, *aggressor,
                          hitData.source, { onTop, 0.f }, magic);
      if (!lease.Current())
        return;
    }
    // Before the health is taken: a soul trap on the blow that kills has to
    // be on its target when they die.
    SpellEffects::Cast how;
    how.personsGame = SpellValues::PersonsGame::LeavesIt;
    how.bothStillHere = [&] { return lease.Current(); };
    for (const auto& effect : enchantment) {
      how.spellId = effect.sourceId;
      if (!SpellEffects::Land(*aggressor, targetActor, how, effect.effectId,
                              effect.item)) {
        return;
      }
      WeaponMagic::TakeSecondValue(*aggressor, targetActor, effect);
    }
    WeaponMagic::LandPoison(*aggressor, targetActor, poison);
    if (!lease.Current())
      return;
  }

  // Read after the event: its listener may have written the target's values,
  // the stamina a block costs for one.
  ActorValues currentActorValues = targetActor.GetChangeForm().actorValues;

  float healthPercentage = currentActorValues.healthPercentage;

  float outBaseHealth = 0.f;
  currentActorValues.healthPercentage = CalculateCurrentHealthPercentage(
    targetActor, damage, healthPercentage, &outBaseHealth);
  if (damage > 0.f && aggressor->IsGodMode())
    currentActorValues.healthPercentage = 0.f;

  currentActorValues.healthPercentage =
    currentActorValues.healthPercentage < 0.f
    ? 0.f
    : currentActorValues.healthPercentage;

  // Thornswood #4507. The killmove this swing asks for is held on the target
  // only while this one write runs; MpActor::Kill plays it if the write's
  // death goes through. A refused death (mp.onDying: somebody going down)
  // never plays one.
  struct KillMoveScope
  {
    MpActor& target;
    ~KillMoveScope() { target.ClearPendingKillMove(); }
  } killMoveScope{ targetActor };
  if (hitData.killMoves && !hitData.killMoves->empty() &&
      !hitData.isBashAttack && !hitData.isHitBlocked &&
      currentActorValues.healthPercentage <= 0.f) {
    auto& espm = partOne.worldState.GetEspm();
    if (const auto idle =
          KillMoves::Pick(espm.GetBrowser(), partOne.worldState.GetEspmCache(),
                          *hitData.killMoves, hitData.isPowerAttack)) {
      targetActor.SetPendingKillMove(aggressor->GetFormId(), *idle);
    }
  }

  targetActor.NetSetPercentages(
    currentActorValues, aggressor,
    std::vector<espm::ActorValue>{ espm::ActorValue::Health });
  if (!lease.Current()) return;
  if (damage > 0 && currentActorValues.healthPercentage < healthPercentage) {
    targetActor.RecordServerCombatTarget(aggressor->GetFormId());
  }
  aggressor->SetLastHitTime(targetActor.GetFormId(), currentHitTime, hand);
  // THORNSWOOD PATCH (Thornswood #9823): Riposte. This blow was the
  // aggressor's next one, so a block before it counts for no other; and a
  // hit the target blocked starts the target's own (HitMods.h).
  aggressor->SetLastBlockedHitAt(std::nullopt);
  if (hitData.isHitBlocked) {
    targetActor.SetLastBlockedHitAt(partOne.worldState.GetTimerNow());
  }

  // TEMPORARY Thornswood #8615, #9552, #8592: what each blow with a person in it did
  // Thornswood #8615 and #8619: testers reported a draugr that took about
  // twenty greatsword swings, and one already nearly dead when first met,
  // and no log said what a swing did. This was a debug line, which the
  // servers do not keep, so each accepted weapon hit on an actor is now one
  // line of the server log: who hit whom (with the target's base, so the
  // variant a leveled placement became is known), with what, and what it
  // did to the target's health. "was" on the first hit of a fight is the
  // health the target met it with.
  // Thornswood #9063: and the attack the blow was struck with.
  // Thornswood #10723: only a blow a person strikes or takes, which is what
  // the three issues are about.
  if (aggressor->IsCreatedAsPlayer() || targetActor.IsCreatedAsPlayer()) {
    spdlog::info(
      "weapon hit: {:x} hit {:x} (base {:x}) with {:x}{}{}{}{}{}: {:.2f} "
      "damage, health {:.1f}% -> {:.1f}% of {:.1f}",
      aggressor->GetFormId(), hitData.target, targetActor.GetBaseId(),
      hitData.source, hitData.attackEvent ? ", attack " : "",
      hitData.attackEvent ? *hitData.attackEvent : std::string(),
      hitData.isPowerAttack ? ", power" : "",
      hitData.isBashAttack ? ", bash" : "",
      hitData.isPerfectBlock     ? ", blocked perfectly"
        : hitData.isHitBlocked ? ", blocked"
                               : "",
      damage, healthPercentage * 100.f,
      currentActorValues.healthPercentage * 100.f, outBaseHealth);
  }
  // END TEMPORARY Thornswood #8615, #9552, #8592

  if (!pacedByServer && !isSplash) {
    SweepBlow(*aggressor, targetActor.GetFormId(), hitData);
  }
}

// THORNSWOOD PATCH (Thornswood #9823). Cleave: a power attack with a
// two-handed weapon that landed on one body lands on everybody else in front
// of the attacker within the weapon's reach (HitMods.h, powerSweepAngle).
// Skyrim's own Sweep perk does this in the attacker's game; here the server
// works it out, from the places it has, so nobody's game is asked who else
// was there. Each is a blow of its own: its own block, armour and roll, and
// the gamemode is asked about each as about any other (BlowEvent.h).
void ActionListener::SweepBlow(MpActor& aggressor, uint32_t struckId,
                               const HitData& struck)
{
  const float angle = HitMods::Of(aggressor, HitMods::kPowerSweepAngle, 0.f);
  if (!(angle > 0.f) || !struck.isPowerAttack || struck.isBashAttack ||
      IsUnarmedAttack(struck.source)) {
    return;
  }
  auto& world = partOne.worldState;
  const auto weapon =
    espm::GetData<espm::WEAP>(struck.source, &world).weapDNAM;
  if (!weapon ||
      (weapon->animType != espm::WEAP::AnimType::TwoHandSword &&
       weapon->animType != espm::WEAP::AnimType::TwoHandAxe)) {
    return;
  }

  // Gathered before any of them is struck: a blow runs scripts, which may
  // add or remove actors, or the attacker.
  constexpr float kDegrees = 57.29577951308232f;
  const NiPoint3 at = aggressor.GetPos();
  const NiPoint3 facing = aggressor.GetViewDirection();
  const uint32_t horse = partOne.mounts.HorseFor(aggressor.GetFormId());
  std::vector<uint32_t> swept;
  for (MpObjectReference* neighbour : world.GetNeighborsByPosition(
         aggressor.GetCellOrWorld().ToFormId(world.espmFiles),
         static_cast<int16_t>(at.x / 4096),
         static_cast<int16_t>(at.y / 4096))) {
    MpActor* actor = neighbour ? neighbour->AsActor() : nullptr;
    if (!actor || actor == &aggressor || actor->GetFormId() == struckId ||
        actor->GetFormId() == horse || actor->IsDead() ||
        actor->IsDisabled() ||
        actor->GetCellOrWorld() != aggressor.GetCellOrWorld() ||
        !InServerNpcReach(aggressor, *actor, struck)) {
      continue;
    }
    NiPoint3 to = actor->GetPos() - at;
    to.z = 0.f;
    const float length = to.Length();
    // Somebody standing in the attacker's own place is in front of nobody.
    if (!(length > 0.f)) {
      continue;
    }
    const float cosine = std::clamp((to * facing) / length, -1.f, 1.f);
    if (std::acos(cosine) * kDegrees <= angle) {
      swept.push_back(actor->GetFormId());
    }
  }
  std::sort(swept.begin(), swept.end());

  const auto held = world.LookupFormById(aggressor.GetFormId());
  const uint64_t runtime = aggressor.GetRuntimeIdentity();
  for (const uint32_t targetId : swept) {
    // The blow before runs scripts, which may have taken either away.
    if (held.get() != &aggressor || aggressor.IsDead() ||
        world.LookupFormById(aggressor.GetFormId()).get() != &aggressor ||
        !aggressor.HasRuntimeIdentity(runtime)) {
      return;
    }
    const auto form = world.LookupFormById(targetId);
    MpActor* target = form ? form->AsActor() : nullptr;
    if (!target || target->IsDead() || target->IsDisabled()) {
      continue;
    }
    HitData blow = struck;
    blow.target = targetId;
    // What was the struck one's alone: its block, whether it had noticed
    // the attacker, and the killmove its game judged fit.
    blow.isHitBlocked = false;
    blow.isSneakAttack = false;
    blow.killMoves.reset();
    OnWeaponHit(&aggressor, target, blow, false, true);
  }
}

void ActionListener::SendPapyrusOnHitEvent(MpActor* aggressor,
                                           MpObjectReference* target,
                                           const HitData& hitData)
{
  if (!aggressor || !target) return;
  // Object targets take the event-only branch, without HitActorLease. The
  // complete synchronous Papyrus dispatch still needs both native lifetimes.
  const auto heldAggressor = partOne.worldState.LookupFormByIdNoLoad(aggressor->GetFormId());
  const auto heldTarget = partOne.worldState.LookupFormByIdNoLoad(target->GetFormId());
  if (heldAggressor.get() != aggressor || heldTarget.get() != target) return;
  auto& browser = partOne.worldState.GetEspm().GetBrowser();
  std::array<VarValue, 7> args;
  args[0] = VarValue(aggressor->ToGameObject()); // akAggressor
  args[1] = VarValue(std::make_shared<EspmGameObject>(
    browser.LookupById(hitData.source)));    // akSource
  // THORNSWOOD (Thornswood #8582). A shot's projectile, its arrow or
  // bolt's: oil pools are set off by fire arrows' (TrapExplosiveGas).
  args[2] = VarValue::None(); // akProjectile
  const auto ammoLookup = ActorCombatValues::ShotAmmo(*aggressor, hitData);
  if (const auto ammo = espm::Convert<espm::AMMO>(ammoLookup.rec)) {
    const uint32_t projectile =
      ammo->GetData(partOne.worldState.GetEspmCache()).projectile;
    if (projectile) {
      const auto projectileLookup =
        browser.LookupById(ammoLookup.ToGlobalId(projectile));
      if (projectileLookup.rec) {
        args[2] = VarValue(std::make_shared<EspmGameObject>(projectileLookup));
      }
    }
  }
  args[3] = VarValue(hitData.isPowerAttack); // abPowerAttack
  args[4] = VarValue(hitData.isSneakAttack); // abSneakAttack
  args[5] = VarValue(hitData.isBashAttack);  // abBashAttack
  args[6] = VarValue(hitData.isHitBlocked);  // abHitBlocked
  target->SendPapyrusEvent("OnHit", args.data(), args.size());
}
