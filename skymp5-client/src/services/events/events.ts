import { EventEmitter } from "eventemitter3";
import { GameLoadEvent } from "./gameLoadEvent";
import { SendMessageEvent } from "./sendMessageEvent";
import { SendRawMessageEvent } from "./sendRawMessageEvent";
import { AnyMessage } from "../messages/anyMessage";
import { SendMessageWithRefrIdEvent } from "./sendMessageWithRefrIdEvent";
import { ApplyDeathStateEvent } from "./applyDeathStateEvent";
import { ApplyKillMoveEvent } from "./applyKillMoveEvent";
import { ConnectionFailed } from "./connectionFailed";
import { ConnectionDenied } from "./connectionDenied";
import { ConnectionAccepted } from "./connectionAccepted";
import { ConnectionDisconnect } from "./connectionDisconnect";
import { ConnectionMessage } from "./connectionMessage";
import { HostStartMessage } from "../messages/hostStartMessage";
import { HostStopMessage } from "../messages/hostStopMessage";
import { SetInventoryMessage } from "../messages/setInventoryMessage";
import { OpenContainerMessage } from "../messages/openContainerMessage";
import { ChangeValuesMessage } from "../messages/changeValuesMessage";
import type { FormModel } from "../../view/model";
import { CreateActorMessage } from "../messages/createActorMessage";
import { DestroyActorMessage } from "../messages/destroyActorMessage";
import { KillMoveMessage } from "../messages/killMoveMessage";
import { GameClockMessage } from "../messages/gameClockMessage";
import { WeaponChargeMessage } from "../messages/weaponChargeMessage";
import { SetRaceMenuOpenMessage } from "../messages/setRaceMenuOpenMessage";
import { SpSnippetMessage } from "../messages/spSnippetMessage";
import { TeleportMessage } from "../messages/teleportMessage";
import { UpdateAnimationMessage } from "../messages/updateAnimationMessage";
import { UpdateAppearanceMessage } from "../messages/updateAppearanceMessage";
import { UpdateEquipmentMessage } from "../messages/updateEquipmentMessage";
import { UpdateGamemodeDataMessage } from "../messages/updateGameModeDataMessage";
import { UpdateMovementMessage } from "../messages/updateMovementMessage";
import { UpdatePropertyMessage } from "../messages/updatePropertyMessage";
import { DeathStateContainerMessage } from "../messages/deathStateContainerMessage";
import { TeleportMessage2 } from "../messages/teleportMessage2";
import { BrowserWindowLoadedEvent } from "./browserWindowLoadedEvent";
import { AuthAttemptEvent } from "./authAttemptEvent";
import { NewLocalLagValueCalculatedEvent } from "./newLocalLagValueCalculatedEvent";
import { AuthNeededEvent } from "./authNeededEvent";
import { QueryBlockSetInventoryEvent } from "./queryBlockSetInventoryEvent";
import { QueryKeyCodeBindings } from "./queryKeyCodeBindings";
import { SpellCastMessage } from "../messages/spellCastMessage";
import { UpdateAnimVariablesMessage } from "../messages/updateAnimVariablesMessage";
import { CustomPacketMessage } from "../messages/customPacketMessage";

import { AnyRawMessageEvent } from "./anyRawMessageEvent";
import { NicknameCreateEvent } from "./nicknameCreateEvent";
import { NicknameDestroyEvent } from "./nicknameDestroyEvent";

type EventTypes = {
    'gameLoad': [GameLoadEvent],

    'sendMessage': [SendMessageEvent<AnyMessage>],
    'sendRawMessage': [SendRawMessageEvent],
    'sendMessageWithRefrId': [SendMessageWithRefrIdEvent<AnyMessage>],
    'flushPlayerEquipment': [],

    'applyDeathStateEvent': [ApplyDeathStateEvent],
    'applyKillMoveEvent': [ApplyKillMoveEvent],

    'connectionFailed': [ConnectionFailed],
    'connectionDenied': [ConnectionDenied],
    'connectionAccepted': [ConnectionAccepted],
    'connectionDisconnect': [ConnectionDisconnect],

    'updateMovementMessage': [ConnectionMessage<UpdateMovementMessage>],
    'updateAnimationMessage': [ConnectionMessage<UpdateAnimationMessage>],
    'updateEquipmentMessage': [ConnectionMessage<UpdateEquipmentMessage>],
    'changeValuesMessage': [ConnectionMessage<ChangeValuesMessage>],
    'ownerHealthApplied': [{ form: FormModel; message: ChangeValuesMessage; health: number }],
    'spellCastMessage': [ConnectionMessage<SpellCastMessage>],
    'updateAnimVariablesMessage': [ConnectionMessage<UpdateAnimVariablesMessage>],
    'updateAppearanceMessage': [ConnectionMessage<UpdateAppearanceMessage>],
    'teleportMessage': [ConnectionMessage<TeleportMessage>],
    'openContainerMessage': [ConnectionMessage<OpenContainerMessage>],
    'hostStartMessage': [ConnectionMessage<HostStartMessage>],
    'hostStopMessage': [ConnectionMessage<HostStopMessage>],
    'setInventoryMessage': [ConnectionMessage<SetInventoryMessage>],
    'createActorMessage': [ConnectionMessage<CreateActorMessage>],
    'destroyActorMessage': [ConnectionMessage<DestroyActorMessage>],
    'setRaceMenuOpenMessage': [ConnectionMessage<SetRaceMenuOpenMessage>],
    'spSnippetMessage': [ConnectionMessage<SpSnippetMessage>],
    'updateGamemodeDataMessage': [ConnectionMessage<UpdateGamemodeDataMessage>],
    'updatePropertyMessage': [ConnectionMessage<UpdatePropertyMessage>],
    'deathStateContainerMessage': [ConnectionMessage<DeathStateContainerMessage>],
    'teleportMessage2': [ConnectionMessage<TeleportMessage2>],
    'customPacketMessage': [ConnectionMessage<CustomPacketMessage>],
    'killMoveMessage': [ConnectionMessage<KillMoveMessage>],
    'gameClockMessage': [ConnectionMessage<GameClockMessage>],
    'weaponChargeMessage': [ConnectionMessage<WeaponChargeMessage>]

    'browserWindowLoaded': [BrowserWindowLoadedEvent],
    'authAttempt': [AuthAttemptEvent],
    'authNeeded': [AuthNeededEvent],
    'anyMessage': [ConnectionMessage<AnyMessage>],
    'anyRawMessage': [AnyRawMessageEvent],
    'newLocalLagValueCalculated': [NewLocalLagValueCalculatedEvent],
    'queryBlockSetInventoryEvent': [QueryBlockSetInventoryEvent],
    'queryKeyCodeBindings': [QueryKeyCodeBindings],
    'nicknameCreate': [NicknameCreateEvent],
    'nicknameDestroy': [NicknameDestroyEvent]
}

// https://blog.makerx.com.au/a-type-safe-event-emitter-in-node-js/
interface TypedEventEmitter<TEvents extends Record<string, any>> {
    emit<TEventName extends keyof TEvents & string>(
        eventName: TEventName,
        ...eventArg: TEvents[TEventName]
    ): void;

    on<TEventName extends keyof TEvents & string>(
        eventName: TEventName,
        handler: (...eventArg: TEvents[TEventName]) => void
    ): void;

    off<TEventName extends keyof TEvents & string>(
        eventName: TEventName,
        handler: (...eventArg: TEvents[TEventName]) => void
    ): void;
}

export type EventEmitterType = TypedEventEmitter<EventTypes>;

export class EventEmitterFactory {
    static makeEventEmitter(): EventEmitterType {
        return (new EventEmitter()) as EventEmitterType;
    }
}
