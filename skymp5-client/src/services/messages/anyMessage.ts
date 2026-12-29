
import { ActivateMessage } from "./activateMessage";
import { ChangeValuesMessage } from "./changeValuesMessage";
import { FallLandingMessage, FallHealthMessage, AfterFallValuesMessage, FallResyncMessage } from "./fallDamageMessage";
import { ConsoleCommandMessage } from "./consoleCommandMessage";
import { CraftItemMessage } from "./craftItemMessage";
import { CreateActorMessage } from "./createActorMessage";
import { CustomEventMessage } from "./customEventMessage";
import { CustomPacketMessage } from "./customPacketMessage";
import { DeathStateContainerMessage } from "./deathStateContainerMessage";
import { DestroyActorMessage } from "./destroyActorMessage";
import { DropItemMessage, DropNamedItemMessage } from "./dropItemMessage";
import { FinishSpSnippetMessage } from "./finishSpSnippetMessage";
import { HitMessage } from "./hitMessage";
import { SpellCastMessage } from "./spellCastMessage";
import { UpdateAnimVariablesMessage } from "./updateAnimVariablesMessage";
import { HostMessage } from "./hostMessage";
import { HostStartMessage } from "./hostStartMessage";
import { HostStopMessage } from "./hostStopMessage";
import { OnEquipMessage } from "./onEquipMessage";
import { OpenContainerMessage } from "./openContainerMessage";
import { PlayerBowShotMessage } from "./playerBowShotMessage";
import { ArrowLandedMessage } from "./arrowLandedMessage";
import { OpenLockMessage } from "./openLockMessage";
import { BreakLockpickMessage } from "./breakLockpickMessage";
import { PoisonWeaponMessage } from "./poisonWeaponMessage";
import { RefillWeaponMessage } from "./refillWeaponMessage";
import { WeaponChargeMessage } from "./weaponChargeMessage";
import { TrapHitMessage } from "./trapHitMessage";
import { PutItemMessage } from "./putItemMessage";
import { SetInventoryMessage } from "./setInventoryMessage";
import { KillMoveMessage } from "./killMoveMessage";
import { GameClockMessage } from "./gameClockMessage";
import { SetRaceMenuOpenMessage } from "./setRaceMenuOpenMessage";
import { SpSnippetMessage } from "./spSnippetMessage";
import { TakeItemMessage } from "./takeItemMessage";
import { TeleportMessage } from "./teleportMessage";
import { TeleportMessage2 } from "./teleportMessage2";
import { UpdateAnimationMessage } from "./updateAnimationMessage";
import { UpdateAppearanceMessage } from "./updateAppearanceMessage";
import { UpdateEquipmentMessage } from "./updateEquipmentMessage";
import { UpdateGamemodeDataMessage } from "./updateGameModeDataMessage";
import { UpdateMovementMessage } from "./updateMovementMessage";
import { UpdatePropertyMessage } from "./updatePropertyMessage";

export type AnyMessage = ActivateMessage
    | ConsoleCommandMessage
    | PutItemMessage
    | TakeItemMessage
    | CraftItemMessage
    | DropItemMessage
    | DropNamedItemMessage
    | HitMessage
    | SpellCastMessage
    | UpdateAnimVariablesMessage
    | OnEquipMessage
    | UpdateMovementMessage
    | UpdateAnimationMessage
    | UpdateEquipmentMessage
    | ChangeValuesMessage
    | FallLandingMessage
    | FallHealthMessage
    | AfterFallValuesMessage
    | FallResyncMessage
    | UpdateAppearanceMessage
    | HostMessage
    | CustomEventMessage
    | CustomPacketMessage
    | FinishSpSnippetMessage
    | TeleportMessage
    | OpenContainerMessage
    | HostStartMessage
    | HostStopMessage
    | SetInventoryMessage
    | CreateActorMessage
    | DestroyActorMessage
    | SetRaceMenuOpenMessage
    | KillMoveMessage
    | GameClockMessage
    | WeaponChargeMessage
    | SpSnippetMessage
    | UpdateGamemodeDataMessage
    | UpdatePropertyMessage
    | DeathStateContainerMessage
    | TeleportMessage2
    | PlayerBowShotMessage
    | ArrowLandedMessage
    | OpenLockMessage
    | BreakLockpickMessage
    | PoisonWeaponMessage
    | RefillWeaponMessage
    | TrapHitMessage
