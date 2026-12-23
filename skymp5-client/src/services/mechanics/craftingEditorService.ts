// THORNSWOOD: the Server Mechanics package's craftingEditorService.ts. The
// server sends the recipe editor's edits (craftingEditorSnapshot, in chunks
// of 10) when asked (craftingEditorSync); this puts each on its recipe in
// the game with setCraftingEditorEntry, one at a time and never while the
// crafting menu is open, so the menu lists the recipes the server will make.
// The server checks every craft against its own copy (CraftService).
import { ClientListener, CombinedController, Sp } from "../services/clientListener";
import {
    CraftingOverride, CRAFTING_CHUNK, CRAFTING_LIMIT, equipmentIdentity, logErrorThrottled, parseCustomPacket,
    restoreBalanceRuntime, sendCustomPacket, uniqueKeys, validCraftingValue,
} from "./mechanicsCommon";

interface Runtime {
    originals: Record<string, CraftingOverride>;
    desired: Record<string, CraftingOverride>;
    connected: boolean; session: string; revision: number;
}
interface Pending { session: string; revision: number; count: number; chunks: Record<number, CraftingOverride[]>; received: number }

export class CraftingEditorService extends ClientListener {
    private runtime: Runtime;
    private pending?: Pending;
    private dirty = true;
    private work: string[] = [];
    private busy = false;
    private retries: Record<string, number> = {};

    constructor(private readonly sp: Sp, private readonly controller: CombinedController) {
        super();
        this.runtime = restoreBalanceRuntime<CraftingOverride>(sp.storage["craftingEditorRuntime"]);
        sp.storage["craftingEditorRuntime"] = this.runtime;
        controller.on("update", () => this.update());
        controller.on("menuClose", () => {
            if (Object.keys(this.retries).length) { this.dirty = true; this.retries = {}; }
        });
        controller.emitter.on("customPacketMessage", (event) => {
            const packet = parseCustomPacket<Record<string, any>>(event.message.contentJsonDump);
            if (packet && packet.customPacketType === "craftingEditorSnapshot") this.receive(packet);
        });
        controller.emitter.on("connectionAccepted", () => {
            this.reset();
            this.runtime.connected = true;
            sendCustomPacket(controller, "craftingEditorSync");
        });
        controller.emitter.on("connectionDisconnect", () => this.reset());
        controller.emitter.on("connectionFailed", () => this.reset());
        controller.emitter.on("connectionDenied", () => this.reset());
        controller.emitter.on("createActorMessage", (event) => {
            if (!event.message.isMe) return;
            this.runtime.connected = true;
            this.dirty = true;
            sendCustomPacket(controller, "craftingEditorSync");
        });
        controller.emitter.on("gameLoad", () => { this.dirty = true; this.retries = {}; });
    }

    private reset(): void {
        this.runtime.connected = false;
        this.runtime.desired = {};
        this.runtime.session = "";
        this.runtime.revision = -1;
        this.pending = undefined;
        this.dirty = true;
        this.retries = {};
    }

    private receive(packet: Record<string, any>): void {
        if (!this.runtime.connected || typeof packet.session !== "string" || !packet.session || packet.session.length > 100
            || !Number.isSafeInteger(packet.revision) || packet.revision < 0
            || !Number.isInteger(packet.count) || packet.count < 1 || packet.count > Math.ceil(CRAFTING_LIMIT / CRAFTING_CHUNK)
            || !Number.isInteger(packet.index) || packet.index < 0 || packet.index >= packet.count
            || !Array.isArray(packet.entries) || packet.entries.length > CRAFTING_CHUNK) return;
        if (packet.session === this.runtime.session && packet.revision <= this.runtime.revision) return;
        if (this.pending && this.pending.session === packet.session && packet.revision < this.pending.revision) return;
        for (const entry of packet.entries)
            if (!entry || !equipmentIdentity(entry.desc) || !validCraftingValue(entry.kind, entry.value)) return;
        if (!this.pending || this.pending.session !== packet.session || this.pending.revision !== packet.revision)
            this.pending = { session: packet.session, revision: packet.revision, count: packet.count, chunks: {}, received: 0 };
        if (this.pending.count !== packet.count) return;
        if (!this.pending.chunks[packet.index]) this.pending.received++;
        this.pending.chunks[packet.index] = packet.entries;
        if (this.pending.received !== packet.count) return;
        const desired: Record<string, CraftingOverride> = {};
        const chunks = this.pending.chunks;
        for (let i = 0; i < packet.count; i++) for (const entry of chunks[i]) {
            const key = `${entry.kind}:${entry.desc.toLowerCase()}`;
            if (desired[key]) { this.pending = undefined; return; }
            desired[key] = entry;
        }
        this.runtime.desired = desired;
        this.runtime.session = packet.session;
        this.runtime.revision = packet.revision;
        this.pending = undefined;
        this.dirty = true;
        this.retries = {};
    }

    private formId(desc: string): number {
        const identity = equipmentIdentity(desc);
        const form = identity ? this.sp.Game.getFormFromFile(identity.localId, identity.plugin) : null;
        if (!form) throw new Error(`Crafting form unavailable: ${desc}`);
        return form.getFormID();
    }

    private update(): void {
        if (this.busy || this.sp.Ui.isMenuOpen("Crafting Menu")) return;
        if (this.dirty) {
            this.work = uniqueKeys(this.runtime.originals, this.runtime.desired);
            this.dirty = false;
        }
        const key = this.work.pop();
        if (!key) return;
        const desired = this.runtime.desired[key];
        const entry = desired || this.runtime.originals[key];
        if (!entry) return;
        try {
            if (typeof this.sp.setCraftingEditorEntry !== "function")
                throw new Error("The recipe editor needs the updated Skyrim Platform");
            const id = this.formId(entry.desc);
            let value: unknown = entry.value;
            if (desired) {
                const recipe = entry.value;
                value = {
                    enabled: recipe.enabled, count: recipe.count, replaceNativeConditions: recipe.replaceNativeConditions,
                    output: this.formId(recipe.output), station: this.formId(recipe.station),
                    inputs: recipe.inputs.map((input) => ({ id: this.formId(input.desc), count: input.count })),
                    gates: recipe.gates ? recipe.gates.map((desc) => this.formId(desc)) : null,
                };
            }
            this.busy = true;
            this.sp.setCraftingEditorEntry(JSON.stringify({ id, kind: entry.kind, value, reset: !desired })).then((ok) => {
                this.busy = false;
                if (!ok) throw new Error("The recipe edit was not applied");
                if (desired) this.runtime.originals[key] = entry;
                else delete this.runtime.originals[key];
            }).catch((error) => {
                this.busy = false;
                this.failed(key, error);
            });
        } catch (error) {
            this.busy = false;
            this.failed(key, error);
        }
    }

    // Tried three times; after that it waits for the next menu closing or
    // snapshot, when every edit is put on again.
    private failed(key: string, error: unknown): void {
        logErrorThrottled(this, "craftingEditorApply", 10000, error);
        const attempts = (this.retries[key] || 0) + 1;
        this.retries[key] = attempts;
        if (attempts < 3) this.work.unshift(key);
    }
}
