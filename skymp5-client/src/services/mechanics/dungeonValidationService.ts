// THORNSWOOD: the Server Mechanics package's dungeonValidationService.ts.
// While an admin walks a dungeon to check it, the server sends up to six
// points at a time (dungeonProbeChallenge); this checks each with
// checkDungeonGeometry (ground, support and headroom for the creature's
// size) or, for a chest or an actor, what the game knows of the reference,
// and answers with ownerPanelDungeonProbeResult. One point a frame, and
// nothing while a cell loads.
import { ConnectionMessage } from "../events/connectionMessage";
import { CustomPacketMessage } from "../messages/customPacketMessage";
import { ClientListener, CombinedController, Sp } from "../services/clientListener";
import { remoteIdToLocalId } from "../../view/worldViewMisc";
import { dispatchBrowserEvent, parseCustomPacket, sendCustomPacket } from "./mechanicsCommon";

export const DUNGEON_PROBE_BATCH = 6;
export const DUNGEON_GEOMETRY_VERSION = 4;

interface DungeonProbe {
    id: string; kind: "slot" | "chest" | "actor"; cell: string; pos: number[];
    radius: number; height: number; referenceId?: number;
}
interface DungeonProbeResult {
    id: string; status: "valid" | "blocked" | "unloaded"; reason: string; groundZ?: number; replace?: boolean;
}
interface DungeonProbeChallenge { customPacketType: "dungeonProbeChallenge"; token: string; cellId: number; probes: DungeonProbe[] }
interface Pending { challenge: DungeonProbeChallenge; results: DungeonProbeResult[] }

export class DungeonValidationService extends ClientListener {
    private pending?: Pending;
    private last?: { token: string; results: DungeonProbeResult[] };
    private checking = false;

    constructor(private readonly sp: Sp, private readonly controller: CombinedController) {
        super();
        controller.emitter.on("customPacketMessage", (e) => this.onPacket(e));
        controller.emitter.on("gameLoad", () => { this.pending = undefined; this.last = undefined; });
        controller.on("update", () => { this.update(); });
    }

    private onPacket(event: ConnectionMessage<CustomPacketMessage>): void {
        const packet = parseCustomPacket<Record<string, any>>(event.message.contentJsonDump);
        if (!packet) return;
        if (packet.customPacketType === "dungeonValidationProgress") {
            dispatchBrowserEvent(this.sp, "dungeonValidationProgress", packet);
            return;
        }
        if (packet.customPacketType !== "dungeonProbeChallenge") return;
        const c = packet as DungeonProbeChallenge;
        const ids: Record<string, true> = {};
        if (typeof c.token !== "string" || c.token.length > 80 || !Number.isInteger(c.cellId) || c.cellId <= 0
            || !Array.isArray(c.probes) || !c.probes.length || c.probes.length > DUNGEON_PROBE_BATCH) return;
        for (const p of c.probes) {
            if (!p || typeof p.id !== "string" || p.id.length > 300 || ids[p.id]
                || ["slot", "chest", "actor"].indexOf(p.kind) === -1 || !Array.isArray(p.pos) || p.pos.length !== 3
                || !p.pos.every((n) => Number.isFinite(n))
                || !Number.isFinite(p.radius) || p.radius < 8 || p.radius > 512
                || !Number.isFinite(p.height) || p.height < 32 || p.height > 1024) return;
            ids[p.id] = true;
        }
        if (this.last && this.last.token === c.token) { this.send(c.token, this.last.results); return; }
        if (this.pending && this.pending.challenge.token === c.token) return;
        this.pending = { challenge: c, results: [] };
    }

    private send(token: string, results: DungeonProbeResult[], error?: string): void {
        const payload: Record<string, unknown> = { token, results };
        if (error) payload.error = error;
        sendCustomPacket(this.controller, "ownerPanelDungeonProbeResult", payload);
    }

    private location(): number | undefined {
        const player = this.sp.Game.getPlayer();
        if (!player) return undefined;
        const world = player.getWorldSpace();
        if (world) return world.getFormID();
        const cell = player.getParentCell();
        return cell ? cell.getFormID() : undefined;
    }

    private loaded(): boolean {
        const player = this.sp.Game.getPlayer();
        return !!player && player.is3DLoaded() && !this.sp.Ui.isMenuOpen("Loading Menu") && !this.sp.Ui.isMenuOpen("Main Menu");
    }

    private update(): void {
        const work = this.pending;
        if (!work || this.checking) return;
        this.checking = true;
        const probe = work.challenge.probes[work.results.length];
        const fail = (error: unknown) => {
            this.checking = false;
            if (this.pending !== work) return;
            this.pending = undefined;
            this.send(work.challenge.token, [], String(error).slice(0, 240));
        };
        const finish = () => {
            this.checking = false;
            if (work.results.length === work.challenge.probes.length) {
                this.last = { token: work.challenge.token, results: work.results };
                this.pending = undefined;
                this.send(work.challenge.token, work.results);
            }
        };
        try {
            if (typeof this.sp.checkDungeonGeometry !== "function" || this.sp.dungeonGeometryVersion !== DUNGEON_GEOMETRY_VERSION)
                throw new Error("Dungeon geometry support is missing or outdated. Update SkyrimPlatformImpl.dll.");
            if (!this.loaded()) {
                // Nothing touches references or physics while a cell loads;
                // the server sends a fresh challenge.
                const results = work.challenge.probes.map((p) => ({ id: p.id, status: "unloaded" as const, reason: "game_loading" }));
                this.last = { token: work.challenge.token, results };
                this.pending = undefined;
                this.checking = false;
                this.send(work.challenge.token, results);
                return;
            }
            const cell = remoteIdToLocalId(work.challenge.cellId);
            if (this.location() !== cell) {
                work.results.push({ id: probe.id, status: "unloaded", reason: "cell_changed" });
                finish();
                return;
            }
            this.check(probe, cell, work).then((result) => {
                if (this.pending !== work) { this.checking = false; return; }
                work.results.push(this.loaded() && this.location() === cell ? result
                    : { id: probe.id, status: "unloaded", reason: "cell_changed" });
                finish();
            }).catch(fail);
        } catch (error) {
            fail(error);
        }
    }

    private check(probe: DungeonProbe, cell: number, work: Pending): Promise<DungeonProbeResult> {
        const reject = (reason: string): DungeonProbeResult => ({ id: probe.id, status: "blocked", reason });
        if (probe.kind === "actor") {
            const referenceId = probe.referenceId || 0;
            if (!Number.isInteger(referenceId) || referenceId <= 0 || referenceId >= 0xff000000)
                return Promise.resolve(reject("invalid_static_actor"));
            const actor = this.sp.Actor.from(this.sp.Game.getFormEx(remoteIdToLocalId(referenceId)));
            if (!actor) return Promise.resolve<DungeonProbeResult>({ id: probe.id, status: "unloaded", reason: "actor_not_loaded" });
            const base = this.sp.ActorBase.from(actor.getBaseObject());
            const protectedActor = !base || actor.isEssential() || base.isEssential() || base.isProtected()
                || actor.getNumReferenceAliases() > 0 || !!actor.getEnableParent();
            return Promise.resolve<DungeonProbeResult>({
                id: probe.id, status: "valid", reason: protectedActor ? "protected_actor_preserved" : "actor_checked",
                replace: !protectedActor && actor.isHostileToActor(this.sp.Game.getPlayer()),
            });
        }
        if (probe.kind === "chest") {
            const chest = this.sp.ObjectReference.from(this.sp.Game.getFormEx(remoteIdToLocalId(probe.referenceId || 0)));
            if (!chest || !chest.is3DLoaded())
                return Promise.resolve<DungeonProbeResult>({ id: probe.id, status: "unloaded", reason: "chest_not_loaded" });
            if (chest.getActorOwner() || chest.getFactionOwner() || chest.getNumReferenceAliases() > 0 || chest.getEnableParent())
                return Promise.resolve(reject("owned_or_quest_chest"));
            // The ground a person stands on to open it, on each side; not the chest itself.
            const sides = [[1, 0], [-1, 0], [0, 1], [0, -1]];
            const next = (i: number): Promise<DungeonProbeResult> => {
                if (i >= sides.length) return Promise.resolve(reject("no_clear_chest_approach"));
                const pos = [probe.pos[0] + sides[i][0] * 160, probe.pos[1] + sides[i][1] * 160, probe.pos[2]];
                return this.sp.checkDungeonGeometry(cell, [{ pos, radius: 32, height: 128 }]).then((results) => {
                    const result = results[0];
                    if (this.pending !== work) return { id: probe.id, status: "unloaded" as const, reason: "validation_cancelled" };
                    if (result && result.status === "valid") return { id: probe.id, status: "valid" as const, reason: "reachable_chest" };
                    if (result && result.status === "unloaded") return { id: probe.id, status: result.status, reason: result.reason };
                    return next(i + 1);
                });
            };
            return next(0);
        }
        return this.sp.checkDungeonGeometry(cell, [{ pos: probe.pos, radius: probe.radius, height: probe.height }])
            .then((results) => {
                const result = results[0];
                return result ? { id: probe.id, status: result.status, reason: result.reason, groundZ: result.groundZ }
                    : reject("missing_geometry_result");
            });
    }
}
