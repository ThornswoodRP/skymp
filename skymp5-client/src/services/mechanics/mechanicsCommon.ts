// THORNSWOOD: what the Server Mechanics package's client services share
// (the package's services/customPacket.ts, browserBridge.ts,
// balanceRuntimeState.ts and the parts of shared/equipmentBalance.ts and
// shared/craftingEditor.ts they read), adapted to this client: its
// ClientListener has no listen helpers, and it is built for ES5.
import { MsgType } from "../../messages";
import { CustomPacketMessage } from "../messages/customPacketMessage";
import { logError } from "../../logging";
import { ClientListener, CombinedController, Sp } from "../services/clientListener";

declare module "skyrimPlatform" {
    // cpp InventoryApi.cpp: an arrow's or bolt's base damage, at run time.
    function setAmmoBaseDamage(ammoId: number, damage: number): void;
    // cpp CraftingEditorApi.cpp: puts one edited recipe on its COBJ, or
    // takes it off ({id, kind: "recipe", value, reset}). Refused while the
    // crafting menu is open.
    function setCraftingEditorEntry(entryJson: string): Promise<boolean>;
    // cpp DungeonGeometryApi.cpp: ground, support and headroom at up to six
    // points of the cell the player is in.
    const dungeonGeometryVersion: number;
    function checkDungeonGeometry(cellId: number, points: { pos: number[]; radius: number; height: number }[]):
        Promise<{ status: "valid" | "blocked" | "unloaded"; reason: string; groundZ?: number }[]>;
}

export type CustomPacketPayload = Record<string, unknown>;

export const sendCustomPacket = (controller: CombinedController, customPacketType: string,
    payload: CustomPacketPayload = {}, reliability: "reliable" | "unreliable" = "reliable"): void => {
    const content: CustomPacketPayload = {};
    for (const key of Object.keys(payload)) content[key] = payload[key];
    // The caller names the packet; a copied field cannot rename it.
    content.customPacketType = customPacketType;
    const message: CustomPacketMessage = {
        t: MsgType.CustomPacket,
        contentJsonDump: JSON.stringify(content),
    };
    controller.emitter.emit("sendMessage", { message, reliability });
};

export const parseCustomPacket = <T = Record<string, unknown>>(contentJsonDump: string): T | undefined => {
    try {
        const payload: unknown = JSON.parse(contentJsonDump);
        return payload !== null && typeof payload === "object" ? payload as T : undefined;
    } catch (e) {
        return undefined;
    }
};

export const dispatchBrowserEvent = (sp: Sp, eventName: string, detail?: unknown): void => {
    if (!sp.browser || !sp.browser.executeJavaScript) return;
    const detailExpr = detail !== undefined ? `, { detail: ${JSON.stringify(detail)} }` : "";
    sp.browser.executeJavaScript(`window.dispatchEvent(new CustomEvent(${JSON.stringify(eventName)}${detailExpr}))`);
};

const lastLogged: Record<string, number> = {};
// One line per service and key in each period, so a failing frame loop does
// not fill the console.
export const logErrorThrottled = (service: ClientListener, key: string, periodMs: number, error: unknown): void => {
    const id = `${service.constructor.name}:${key}`;
    const now = Date.now();
    if (lastLogged[id] !== undefined && now - lastLogged[id] < periodMs) return;
    lastLogged[id] = now;
    logError(service, key, error);
};

export function runtimeRecord(value: unknown): value is Record<string, unknown> {
    return value !== null && typeof value === "object" && !Array.isArray(value);
}

/** A Skyrim Platform storage slot that was never set is not undefined, so each field is checked. */
export function restoreBalanceRuntime<T, Original = T>(value: unknown): {
    originals: Record<string, Original>; desired: Record<string, T>;
    connected: boolean; session: string; revision: number;
} {
    const stored: Record<string, unknown> = runtimeRecord(value) ? value : {};
    return {
        // Originals outlive a script reload, so a reset still puts back the
        // values the game had before an override.
        originals: runtimeRecord(stored.originals) ? stored.originals as Record<string, Original> : {},
        desired: runtimeRecord(stored.desired) ? stored.desired as Record<string, T> : {},
        connected: stored.connected === true,
        session: typeof stored.session === "string" ? stored.session : "",
        revision: typeof stored.revision === "number" && Number.isSafeInteger(stored.revision) && stored.revision >= -1
            ? stored.revision : -1,
    };
}

export const uniqueKeys = (...records: Record<string, unknown>[]): string[] => {
    const seen: Record<string, true> = {};
    const keys: string[] = [];
    for (const record of records) for (const key of Object.keys(record)) {
        if (!seen[key]) { seen[key] = true; keys.push(key); }
    }
    return keys;
};

// shared/equipmentBalance.ts
export type EquipmentKind = "WEAP" | "AMMO";
export interface EquipmentBaseOverride { desc: string; kind: EquipmentKind; value: number }
export const EQUIPMENT_BALANCE_CHUNK = 100;
export const EQUIPMENT_BALANCE_LIMIT = 20000;
export function validEquipmentValue(kind: unknown, value: unknown): value is number {
    return (kind === "WEAP" || kind === "AMMO") && typeof value === "number"
        && Number.isInteger(value) && value >= 0 && value <= 32767;
}
/** A FormDesc ("1397e:Skyrim.esm") keeps the plugin, so it works for light plugins too. */
export function equipmentIdentity(desc: unknown): { localId: number; plugin: string } | undefined {
    if (typeof desc !== "string" || desc.length > 300) return undefined;
    const match = /^([0-9a-f]{1,6}):([^\\/:\x00-\x1f]+\.(?:esm|esp|esl))$/i.exec(desc);
    if (!match) return undefined;
    return { localId: parseInt(match[1], 16), plugin: match[2] };
}

// shared/craftingEditor.ts
export interface CraftingIngredient { desc: string; count: number }
export interface RecipeValue {
    enabled: boolean; inputs: CraftingIngredient[]; output: string; count: number; station: string;
    /** null keeps the recipe's own conditions; a list replaces them with these perk gates. */
    gates: string[] | null;
    replaceNativeConditions?: true;
}
export interface CraftingOverride { desc: string; kind: "recipe"; value: RecipeValue }
export const CRAFTING_LIMIT = 10000;
export const CRAFTING_CHUNK = 10;
const craftInteger = (value: unknown, min: number, max: number): value is number =>
    typeof value === "number" && Number.isSafeInteger(value) && value >= min && value <= max;
const distinct = (values: string[]): boolean => {
    const seen: Record<string, true> = {};
    for (const value of values) { const key = value.toLowerCase(); if (seen[key]) return false; seen[key] = true; }
    return true;
};
export function validCraftingValue(kind: unknown, raw: unknown): raw is RecipeValue {
    if (kind !== "recipe" || !runtimeRecord(raw)) return false;
    const value = raw as any;
    return typeof value.enabled === "boolean" && !!equipmentIdentity(value.output) && !!equipmentIdentity(value.station)
        && craftInteger(value.count, 1, 65535) && Array.isArray(value.inputs) && value.inputs.length >= 1 && value.inputs.length <= 32
        && value.inputs.every((item: any) => item && equipmentIdentity(item.desc) && craftInteger(item.count, 1, 100000))
        && distinct(value.inputs.map((item: CraftingIngredient) => item.desc))
        && (value.replaceNativeConditions === undefined ||
            (value.replaceNativeConditions === true && Array.isArray(value.gates) && value.gates.length > 0))
        && (value.gates === null || (Array.isArray(value.gates) && value.gates.length <= 16
            && value.gates.every((gate: unknown) => !!equipmentIdentity(gate)) && distinct(value.gates)));
}
