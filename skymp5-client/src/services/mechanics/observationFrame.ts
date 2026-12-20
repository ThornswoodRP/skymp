/** Server observation poses are separate from the ordinary world model. */
export interface ObservationPose {
    id: number;
    baseId: number;
    pos: number[];
    rot: number[];
    dead: boolean;
}
export interface ObservationFrame {
    target: number;
    world: number;
    actors: ObservationPose[];
}
const id = (value: unknown): value is number => typeof value === "number" && Number.isInteger(value) && value > 0 && value <= 0xffffffff;
const vector = (value: unknown): value is number[] => Array.isArray(value) && value.length === 3 && value.every(n => Number.isFinite(n) && Math.abs(n) <= 1e7);

export function decodeObservationFrame(raw: string): ObservationFrame | undefined {
    if (typeof raw !== "string" || raw.length > 32768) return undefined;
    let packet: any;
    try { packet = JSON.parse(raw); } catch (_) { return undefined; }
    if (!packet || packet.customPacketType !== "thornswoodObservationFrame" || !id(packet.target) || !id(packet.world) ||
        !Array.isArray(packet.actors) || !packet.actors.length || packet.actors.length > 48) return undefined;
    const ids = new Set<number>();
    const actors: ObservationPose[] = [];
    for (const row of packet.actors) {
        if (!row || !id(row.id) || ids.has(row.id) || !Number.isInteger(row.baseId) || row.baseId < 0 || row.baseId > 0xffffffff ||
            !vector(row.pos) || !vector(row.rot) || typeof row.dead !== "boolean") return undefined;
        ids.add(row.id);
        actors.push({ id:row.id,baseId:row.baseId,pos:row.pos.slice(),rot:row.rot.slice(),dead:row.dead });
    }
    if (actors[0].id !== packet.target || actors[0].dead) return undefined;
    return { target:packet.target,world:packet.world,actors };
}

/** The receiver must explicitly arm a target; stray frames never start rendering. */
export class ObservationFrames {
    private target?: number;
    private leaseEnd = 0;
    private latest?: ObservationFrame;
    arm(target: number, now: number): boolean {
        if (!id(target)) return false;
        this.target=target;this.leaseEnd=now+3000;this.latest=undefined;
        return true;
    }
    accept(raw: string, now: number): boolean {
        if (this.target===undefined || now>=this.leaseEnd) { this.clear(); return false; }
        const frame=decodeObservationFrame(raw);
        if (!frame || frame.target!==this.target) return false;
        this.latest=frame;this.leaseEnd=now+3000;return true;
    }
    read(now: number): ObservationFrame | undefined {
        if(now>=this.leaseEnd){this.clear();return undefined;}
        return this.latest ? { target:this.latest.target,world:this.latest.world,
            actors:this.latest.actors.map(a=>({ ...a,pos:a.pos.slice(),rot:a.rot.slice() })) } : undefined;
    }
    clear(): void {this.target=undefined;this.leaseEnd=0;this.latest=undefined;}
}
