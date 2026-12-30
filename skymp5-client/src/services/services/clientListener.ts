import * as sp from "skyrimPlatform";
import { EventEmitterType } from "../events/events";

export interface ClientListenerEvents {
    on: typeof sp.on,
    once: typeof sp.once
};

// these are only available in the git version, so we augment the module
// TODO: use typings from the current codebase, not npm module
declare module "skyrimPlatform" {
    // Thornswood #11207. Live links, including the camera after a dismount.
    function getMountInteraction(actorId: number): {
        horse: number; rider: number; transitioning: boolean; camera: boolean;
    } | null;
    // Thornswood #8899. Health points on the local actor immediately
    // before and after Skyrim applied this fall, delivered before update.
    interface FallDamageEvent {
        before: number;
        after: number;
        maximum: number;
    }
    function on(eventName: 'fallDamage', callback: (event: FallDamageEvent) => void): EventHandle;
    function once(eventName: 'fallDamage', callback: (event: FallDamageEvent) => void): EventHandle;
    interface ContainerChangedEvent {
        // The set name on the precise item leaving the pack (#4566).
        droppedName?: string;
    }
    // Thornswood #9522. The character was placed in the world by a move, with
    // no save loaded: begins the live world for the game's menus, as a
    // finished load does.
    interface MpClientPlugin {
        worldEntered(): void;
    }
    // Poll completion of work queued before this call. It does not imply
    // successful mutation: compare inventory after completion and retry.
    function getInventoryQueueFence(): () => boolean;
    function getActiveBoundItems(actorId: number): number[];
    // Thornswood #1651. Renames count units of baseId named `from` in the
    // reference's inventory to `to`, where they lie. False when no set of
    // its extra lists holds exactly those units; nothing is changed then.
    function renameInventoryItems(refrId: number, baseId: number, from: string, to: string, count: number): boolean;
    // Thornswood #10528. The charge left, in points, on the weapon of baseId
    // this person has in that hand, where it lies. Nothing when it is not
    // there.
    function setWornCharge(baseId: number, isLeft: boolean, charge: number): void;
    // Thornswood #2146. Takes counts[i] units away from the reference's extra
    // list at indexes[i] of baseId (as getExtraContainerChanges lists them,
    // listCount of them), then `plain` units that have no list. False, and
    // nothing taken, when the game is paused or the lists are not those.
    function removeInventoryItems(refrId: number, baseId: number, listCount: number, indexes: number[], counts: number[], plain: number): boolean;
    // Thornswood #1649. Builds, under formId, the brewed potion the server
    // keeps by its contents. True when a potion has that id afterwards.
    function createMadePotion(formId: number, name: string, poison: boolean, effectIds: number[], magnitudes: number[], areas: number[], durations: number[]): boolean;
    // Thornswood #4513. Builds, under formId, the enchantment the server
    // keeps by its contents, for a weapon or for armour. True when an
    // enchantment has that id afterwards.
    function createMadeEnchantment(formId: number, weapon: boolean, effectIds: number[], magnitudes: number[], areas: number[], durations: number[]): boolean;
    function getExteriorCellCoordinates(cellId: number): number[] | undefined;
    function setTextsVisibility(visibility: 'inheritBrowser' | 'off' | 'on'): void;
    function getTextsVisibility(): 'inheritBrowser' | 'off' | 'on';
    function setTextRefr(textId: number, refrFormId: number): void; // pass 0 to detach
    function setTextRefrNode(textId: number, nodeName: string): void;
    function setTextRefrOffset(textId: number, offset: number[]): void;
    function setTextRefrScreenOffset(textId: number, offset: number[]): void;
    function getTextRefr(textId: number): number;
    function getTextRefrNode(textId: number): string;
    function getTextRefrOffset(textId: number): number[];
    function getTextRefrScreenOffset(textId: number): number[];
    // Thornswood #4661. Sets the whole days the game's Calendar counts, which
    // the day of the week is taken from. Writing the GameDaysPassed global
    // alone is lost the next frame. A whole number from 0 below 2^24.
    function setCalendarDaysPassed(wholeDays: number): void;
    // Thornswood #8993. An arrow came to rest in the world: stuck in the
    // ground or in something that is not a body. Where it lies, and how it
    // is turned in degrees. The projectile is this game's own drawn arrow.
    // Ammo is undefined for one a spell fired (Thornswood #8569).
    interface ArrowLandedEvent {
        projectile: ObjectReference | undefined;
        shooter: Actor | undefined;
        ammo: Ammo | undefined;
        stuckIn: ObjectReference | undefined;
        x: number;
        y: number;
        z: number;
        angleX: number;
        angleY: number;
        angleZ: number;
    }
    function on(eventName: 'arrowLanded', callback: (event: ArrowLandedEvent) => void): EventHandle;
    function once(eventName: 'arrowLanded', callback: (event: ArrowLandedEvent) => void): EventHandle;
    // Thornswood #8991. A trap's moving part touched somebody: the game's
    // TESTrapHitEvent. kind is its flag: 2 when the touch starts, 0 while it
    // goes on, 1 when it ends.
    interface TrapHitEvent {
        trap: ObjectReference | undefined;
        target: ObjectReference | undefined;
        kind: number;
    }
    function on(eventName: 'trapHit', callback: (event: TrapHitEvent) => void): EventHandle;
    function once(eventName: 'trapHit', callback: (event: TrapHitEvent) => void): EventHandle;
    // Thornswood #4618. While asked, the game does nothing for a spell tome
    // this character reads, and tomeRead names it. False when the game's
    // reads could not be hooked.
    function setTomeReadsAsked(asked: boolean): boolean;
    interface TomeReadEvent {
        bookId: number;
    }
    function on(eventName: 'tomeRead', callback: (event: TomeReadEvent) => void): EventHandle;
    function once(eventName: 'tomeRead', callback: (event: TomeReadEvent) => void): EventHandle;
    // Thornswood #9057. A hook script: JavaScript source defining enter(ctx)
    // and/or leave(ctx), run on the game thread that sends the event, so the
    // game never waits for this thread. It sees its ctx, hooksStorage and its
    // own variables only; ctx.animEventName = "" blanks the event. A handler
    // object is now told after the game finished the event, and cannot
    // change it.
    namespace SendAnimationEventHook {
        interface Target {
            add(script: string, minSelfId?: number, maxSelfId?: number, eventPattern?: string): number;
        }
    }
    // Thornswood #9057. What the client tells its hook scripts and they tell
    // it: booleans, numbers and strings; undefined erases the key.
    type HooksStorageValue = boolean | number | string;
    interface HooksStorage {
        get(key: string): HooksStorageValue | undefined;
        set(key: string, value: HooksStorageValue | undefined): void;
        has(key: string): boolean;
        erase(key: string): void;
        // In one step, as this thread and a game thread may count the same
        // key: add puts delta (default 1) on the number there, dropping the
        // key at 0 or below; take uses up one (a number above 0, or true).
        add(key: string, delta?: number): number;
        take(key: string): boolean;
        // append adds text to the end of the string there; pop returns what
        // is there and erases it, in one step.
        append(key: string, text: string): void;
        pop(key: string): HooksStorageValue | undefined;
    }
    let hooksStorage: HooksStorage;
}

export type Sp = Omit<typeof sp, "on" | "once">;

export abstract class ClientListener {
    // Don't let TypeScript treat this class as empty
    private _nonEmptyClassMark = '';
}

export type ClientListenerConstructor<T> = {
    new(...args: any[]): T;
    readonly name: string;
}

export type ListenerLookupController = {
    lookupListener<T extends ClientListener>(constructor: ClientListenerConstructor<T>): T;
};

export type EventsController = {
    readonly on: typeof sp.on,
    readonly once: typeof sp.once,
    readonly emitter: EventEmitterType
};

export type CombinedController = EventsController & ListenerLookupController;
