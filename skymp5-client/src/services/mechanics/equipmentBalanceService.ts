// THORNSWOOD: the Server Mechanics package's equipmentBalanceService.ts.
// The server sends its weapon and ammo damage overrides
// (equipmentBalanceSnapshot, in chunks of 100) when asked
// (equipmentBalanceSync); this puts them on the base forms so the game shows
// what the server deals, and puts the game's own values back when an
// override goes. Never unequips or recreates an item.
import { ClientListener, CombinedController, Sp } from "../services/clientListener";
import {
    EquipmentBaseOverride, EQUIPMENT_BALANCE_CHUNK, EQUIPMENT_BALANCE_LIMIT, equipmentIdentity,
    logErrorThrottled, parseCustomPacket, restoreBalanceRuntime, sendCustomPacket, uniqueKeys, validEquipmentValue,
} from "./mechanicsCommon";

type Original = { desc: string; kind: EquipmentBaseOverride["kind"]; value: number | null };
interface Runtime {
    originals: Record<string, Original>;
    desired: Record<string, EquipmentBaseOverride>;
    connected: boolean;
    session: string;
    revision: number;
}
interface Pending { session: string; revision: number; count: number; chunks: Record<number, EquipmentBaseOverride[]>; received: number }

export class EquipmentBalanceService extends ClientListener {
    private runtime: Runtime;
    private pending?: Pending;
    private work: string[] = [];
    private dirty = true;

    constructor(private readonly sp: Sp, private readonly controller: CombinedController) {
        super();
        this.runtime = restoreBalanceRuntime<EquipmentBaseOverride, Original>(sp.storage["equipmentBalanceRuntime"]);
        sp.storage["equipmentBalanceRuntime"] = this.runtime;
        controller.on("update", () => this.update());
        controller.on("menuOpen", (event) => {
            if (event.name === "InventoryMenu" || event.name === "ContainerMenu" || event.name === "MagicMenu") this.dirty = true;
        });
        controller.emitter.on("customPacketMessage", (event) => {
            const packet = parseCustomPacket<Record<string, any>>(event.message.contentJsonDump);
            if (packet && packet.customPacketType === "equipmentBalanceSnapshot") this.receive(packet);
        });
        controller.emitter.on("connectionAccepted", () => {
            this.reset();
            this.runtime.connected = true;
            sendCustomPacket(controller, "equipmentBalanceSync", { extended: true });
        });
        controller.emitter.on("connectionDisconnect", () => this.reset());
        controller.emitter.on("connectionFailed", () => this.reset());
        controller.emitter.on("createActorMessage", (event) => {
            if (!event.message.isMe) return;
            this.runtime.connected = true;
            this.dirty = true;
            sendCustomPacket(controller, "equipmentBalanceSync", { extended: true });
        });
        controller.emitter.on("gameLoad", () => { this.dirty = true; });
    }

    private reset(): void {
        this.runtime.connected = false;
        this.runtime.desired = {};
        this.runtime.session = "";
        this.runtime.revision = -1;
        this.pending = undefined;
        this.dirty = true;
    }

    private receive(packet: Record<string, any>): void {
        if (!this.runtime.connected || typeof packet.session !== "string" || packet.session.length > 100
            || !Number.isSafeInteger(packet.revision) || packet.revision < 0
            || !Number.isInteger(packet.count) || packet.count < 1
            || packet.count > Math.ceil(EQUIPMENT_BALANCE_LIMIT / EQUIPMENT_BALANCE_CHUNK)
            || !Number.isInteger(packet.index) || packet.index < 0 || packet.index >= packet.count
            || !Array.isArray(packet.entries) || packet.entries.length > EQUIPMENT_BALANCE_CHUNK) return;
        if (packet.session === this.runtime.session && packet.revision <= this.runtime.revision) return;
        if (this.pending && this.pending.session === packet.session && packet.revision < this.pending.revision) return;
        const entries: EquipmentBaseOverride[] = [];
        for (const entry of packet.entries) {
            if (!entry || !equipmentIdentity(entry.desc) || !validEquipmentValue(entry.kind, entry.value)) return;
            entries.push({ desc: entry.desc, kind: entry.kind, value: entry.value });
        }
        if (!this.pending || this.pending.session !== packet.session || this.pending.revision !== packet.revision)
            this.pending = { session: packet.session, revision: packet.revision, count: packet.count, chunks: {}, received: 0 };
        if (this.pending.count !== packet.count) return;
        if (!this.pending.chunks[packet.index]) this.pending.received++;
        this.pending.chunks[packet.index] = entries;
        if (this.pending.received !== packet.count) return;
        const desired: Record<string, EquipmentBaseOverride> = {};
        const chunks = this.pending.chunks;
        for (let index = 0; index < packet.count; index++) for (const entry of chunks[index]) {
            const key = entry.desc.toLowerCase();
            if (desired[key]) { this.pending = undefined; return; }
            desired[key] = entry;
        }
        this.runtime.desired = desired;
        this.runtime.session = packet.session;
        this.runtime.revision = packet.revision;
        this.pending = undefined;
        this.dirty = true;
    }

    private update(): void {
        if (this.dirty) {
            this.work = uniqueKeys(this.runtime.originals, this.runtime.desired);
            this.dirty = false;
        }
        // A snapshot can hold many items: a bounded number of game calls a frame.
        for (let count = 0; count < EQUIPMENT_BALANCE_CHUNK && this.work.length; count++) {
            const key = this.work.pop() as string;
            const desired = this.runtime.desired[key];
            const original = this.runtime.originals[key];
            const entry = desired || original;
            if (!entry) continue;
            try {
                const identity = equipmentIdentity(entry.desc);
                const form = identity ? this.sp.Game.getFormFromFile(identity.localId, identity.plugin) : null;
                if (!form) throw new Error(`Equipment form unavailable: ${entry.desc}`);
                const value = desired ? desired.value : original ? original.value : null;
                let previous: number | null;
                if (entry.kind === "AMMO") {
                    const ammo = this.sp.Ammo.from(form);
                    if (!ammo || value === null) throw new Error(`Ammo form unavailable: ${entry.desc}`);
                    previous = original ? original.value : ammo.getDamage();
                    this.sp.setAmmoBaseDamage(form.getFormID(), value);
                } else {
                    const weapon = this.sp.Weapon.from(form);
                    if (!weapon || value === null) throw new Error(`Weapon form unavailable: ${entry.desc}`);
                    previous = original ? original.value : weapon.getBaseDamage();
                    weapon.setBaseDamage(value);
                }
                if (desired && !original) this.runtime.originals[key] = { desc: entry.desc, kind: entry.kind, value: previous };
                if (!desired) delete this.runtime.originals[key];
            } catch (error) {
                logErrorThrottled(this, "equipmentBaseApply", 10000, error);
            }
        }
    }
}
