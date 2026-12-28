#include "PacketParser.h"
#include "AnimationData.h"
#include "Exceptions.h"
#include "HitData.h"
#include "JsonUtils.h"
#include "MessageSerializerFactory.h"
#include "Messages.h"
#include "MpActor.h"
#include "MsgType.h"
#include "SpellCastData.h"
#include <simdjson.h>
#include <slikenet/BitStream.h>

struct PacketParser::Impl
{
  simdjson::dom::parser simdjsonParser;
  std::shared_ptr<MessageSerializer> serializer;
  std::once_flag jsonWarning;
};

PacketParser::PacketParser()
{
  pImpl.reset(new Impl);
  pImpl->serializer = MessageSerializerFactory::CreateMessageSerializer();
}

void PacketParser::TransformPacketIntoAction(Networking::UserId userId,
                                             Networking::PacketData data,
                                             size_t length,
                                             ActionListener& actionListener)
{
  if (!length) {
    throw std::runtime_error("Zero-length message packets are not allowed");
  }

  RawMessageData rawMsgData{
    data,
    length,
    userId,
  };

  auto result = pImpl->serializer->Deserialize(data, length);
  if (result != std::nullopt) {
    if (result->format == DeserializeInputFormat::Json) {
      std::call_once(pImpl->jsonWarning, [&] {
        spdlog::warn("PacketParser::TransformPacketIntoAction - 1-st time "
                     "encountered a JSON packet, userId={}, msgType={}",
                     userId, static_cast<int64_t>(result->msgType));
      });
    }
    // Moves queued in this pump go out before whatever the sender did next
    // (Thornswood #9058, MoveRelayBatch.h).
    if (result->msgType != MsgType::UpdateMovement) {
      actionListener.FlushMoveRelays();
    }
    switch (result->msgType) {
      case MsgType::Invalid: {
        return;
      }
      case MsgType::Activate: {
        auto message =
          reinterpret_cast<ActivateMessage*>(result->message.get());
        actionListener.OnActivate(rawMsgData, *message);
        return;
      }
      case MsgType::ConsoleCommand: {
        auto message =
          reinterpret_cast<ConsoleCommandMessage*>(result->message.get());
        actionListener.OnConsoleCommand(rawMsgData, *message);
        return;
      }
      case MsgType::CraftItem: {
        auto message =
          reinterpret_cast<CraftItemMessage*>(result->message.get());
        actionListener.OnCraftItem(rawMsgData, *message);
        return;
      }
      case MsgType::CustomEvent: {
        auto message =
          reinterpret_cast<CustomEventMessage*>(result->message.get());
        actionListener.OnCustomEvent(rawMsgData, *message);
        return;
      }
      case MsgType::DropItem: {
        auto message =
          reinterpret_cast<DropItemMessage*>(result->message.get());
        actionListener.OnDropItem(rawMsgData, *message);
        return;
      }
      case MsgType::DropNamedItem: {
        auto message =
          reinterpret_cast<DropNamedItemMessage*>(result->message.get());
        actionListener.OnDropNamedItem(rawMsgData, *message);
        return;
      }
      case MsgType::OnHit: {
        auto message = reinterpret_cast<HitMessage*>(result->message.get());
        actionListener.OnHit(rawMsgData, *message);
        return;
      }
      case MsgType::Host: {
        auto message = reinterpret_cast<HostMessage*>(result->message.get());
        actionListener.OnHostAttempt(rawMsgData, *message);
        return;
      }
      case MsgType::UpdateMovement: {
        auto message =
          reinterpret_cast<UpdateMovementMessage*>(result->message.get());
        actionListener.OnUpdateMovement(rawMsgData, *message);
        return;
      }
      case MsgType::UpdateAnimation: {
        auto message =
          reinterpret_cast<UpdateAnimationMessage*>(result->message.get());
        actionListener.OnUpdateAnimation(rawMsgData, *message);
        return;
      }
      case MsgType::UpdateEquipment: {
        auto message =
          reinterpret_cast<UpdateEquipmentMessage*>(result->message.get());
        actionListener.OnUpdateEquipment(rawMsgData, *message);
        return;
      }
      case MsgType::FallLanding: {
        auto message =
          reinterpret_cast<FallLandingMessage*>(result->message.get());
        actionListener.OnFallLanding(rawMsgData, *message);
        return;
      }
      case MsgType::FallHealth: {
        auto message =
          reinterpret_cast<FallHealthMessage*>(result->message.get());
        actionListener.OnFallHealth(rawMsgData, *message);
        return;
      }
      case MsgType::FallResync: {
        auto message =
          reinterpret_cast<FallResyncMessage*>(result->message.get());
        actionListener.OnFallResync(rawMsgData, *message);
        return;
      }
      case MsgType::AfterFallValues: {
        auto message =
          reinterpret_cast<AfterFallValuesMessage*>(result->message.get());
        actionListener.OnAfterFallValues(rawMsgData, *message);
        return;
      }
      case MsgType::ChangeValues: {
        auto message =
          reinterpret_cast<ChangeValuesMessage*>(result->message.get());
        actionListener.OnChangeValues(rawMsgData, *message);
        return;
      }
      case MsgType::CustomPacket: {
        auto message =
          reinterpret_cast<CustomPacketMessage*>(result->message.get());
        actionListener.OnCustomPacket(rawMsgData, *message);
        return;
      }
      case MsgType::UpdateAppearance: {
        auto message =
          reinterpret_cast<UpdateAppearanceMessage*>(result->message.get());
        actionListener.OnUpdateAppearance(rawMsgData, *message);
        return;
      }
      case MsgType::UpdateProperty: {
        return;
      }
      case MsgType::PutItem: {
        auto message =
          reinterpret_cast<PutItemMessage*>(result->message.get());
        actionListener.OnPutItem(rawMsgData, *message);
        return;
      }
      case MsgType::TakeItem: {
        auto message =
          reinterpret_cast<TakeItemMessage*>(result->message.get());
        actionListener.OnTakeItem(rawMsgData, *message);
        return;
      }
      case MsgType::FinishSpSnippet: {
        auto message =
          reinterpret_cast<FinishSpSnippetMessage*>(result->message.get());
        actionListener.OnFinishSpSnippet(rawMsgData, *message);
        return;
      }
      case MsgType::OnEquip: {
        auto message =
          reinterpret_cast<OnEquipMessage*>(result->message.get());
        actionListener.OnEquip(rawMsgData, *message);
        return;
      }
      case MsgType::SpellCast: {
        auto message =
          reinterpret_cast<SpellCastMessage*>(result->message.get());
        actionListener.OnSpellCast(rawMsgData, *message);
        return;
      }
      case MsgType::UpdateAnimVariables: {
        auto message =
          reinterpret_cast<UpdateAnimVariablesMessage*>(result->message.get());
        actionListener.OnUpdateAnimVariables(rawMsgData, *message);
        return;
      }
      case MsgType::PlayerBowShot: {
        auto message =
          reinterpret_cast<PlayerBowShotMessage*>(result->message.get());
        actionListener.OnPlayerBowShot(rawMsgData, *message);
        break;
      }
      case MsgType::ArrowLanded: {
        auto message =
          reinterpret_cast<ArrowLandedMessage*>(result->message.get());
        actionListener.OnArrowLanded(rawMsgData, *message);
        return;
      }
      case MsgType::OpenLock: {
        auto message =
          reinterpret_cast<OpenLockMessage*>(result->message.get());
        actionListener.OnOpenLock(rawMsgData, *message);
        return;
      }
      case MsgType::BreakLockpick: {
        auto message =
          reinterpret_cast<BreakLockpickMessage*>(result->message.get());
        actionListener.OnBreakLockpick(rawMsgData, *message);
        return;
      }
      case MsgType::PoisonWeapon: {
        auto message =
          reinterpret_cast<PoisonWeaponMessage*>(result->message.get());
        actionListener.OnPoisonWeapon(rawMsgData, *message);
        return;
      }
      case MsgType::RefillWeapon: {
        auto message =
          reinterpret_cast<RefillWeaponMessage*>(result->message.get());
        actionListener.OnRefillWeapon(rawMsgData, *message);
        return;
      }
      case MsgType::TrapHit: {
        auto message =
          reinterpret_cast<TrapHitMessage*>(result->message.get());
        actionListener.OnTrapHit(rawMsgData, *message);
        return;
      }
      default: {
        spdlog::error("PacketParser.cpp doesn't implement MsgType {}",
                      static_cast<int64_t>(result->msgType));
        return;
      }
    }
  }
}
