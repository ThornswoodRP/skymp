import * as sp from "skyrimPlatform";
import { EventEmitterType } from "../events/events";

export interface ClientListenerEvents {
    on: typeof sp.on,
    once: typeof sp.once
};

// these are only available in the git version, so we augment the module
// TODO: use typings from the current codebase, not npm module
declare module "skyrimPlatform" {
    // Poll completion of work queued before this call. It does not imply
    // successful mutation: compare inventory after completion and retry.
    function getInventoryQueueFence(): () => boolean;
    function getActiveBoundItems(actorId: number): number[];
    // Thornswood #1651. Renames count units of baseId named `from` in the
    // reference's inventory to `to`, where they lie. False when no set of
    // its extra lists holds exactly those units; nothing is changed then.
    function renameInventoryItems(refrId: number, baseId: number, from: string, to: string, count: number): boolean;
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
    interface ArrowLandedEvent {
        projectile: ObjectReference | undefined;
        shooter: Actor | undefined;
        ammo: Ammo;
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
