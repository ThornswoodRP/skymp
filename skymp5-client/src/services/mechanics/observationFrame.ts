/** Server observation poses are separate from the ordinary world model. */
export interface ObservationPose {
    id: number;
    baseId: number;
    pos: number[];
    rot: number[];
    dead: boolean;
}
export interface ObservationFrame {
    session: string;
    sequence: number;
    target: number;
    world: number;
    actors: ObservationPose[];
}
export const observationSessionId = (value: unknown): value is string => typeof value === "string" && /^[1-9][0-9]{0,19}$/.test(value);
export const observationFormId = (value: unknown): value is number => typeof value === "number" && Number.isInteger(value) && value > 0 && value <= 0xffffffff;
const vector = (value: unknown): value is number[] => Array.isArray(value) && value.length === 3 && value.every(n => Number.isFinite(n) && Math.abs(n) <= 1e7);

export function decodeObservationFrame(raw: string): ObservationFrame | undefined {
    if (typeof raw !== "string" || raw.length > 32768) return undefined;
    let packet: any;
    try { packet = JSON.parse(raw); } catch (_) { return undefined; }
    if (!packet || packet.customPacketType !== "thornswoodObservationFrame" || !observationSessionId(packet.session) || !observationFormId(packet.sequence) || !observationFormId(packet.target) || !observationFormId(packet.world) ||
        !Array.isArray(packet.actors) || !packet.actors.length || packet.actors.length > 48) return undefined;
    const ids = new Set<number>();
    const actors: ObservationPose[] = [];
    for (const row of packet.actors) {
        if (!row || !observationFormId(row.id) || ids.has(row.id) || !Number.isInteger(row.baseId) || row.baseId < 0 || row.baseId > 0xffffffff ||
            !vector(row.pos) || !vector(row.rot) || typeof row.dead !== "boolean") return undefined;
        ids.add(row.id);
        actors.push({ id:row.id,baseId:row.baseId,pos:row.pos.slice(),rot:row.rot.slice(),dead:row.dead });
    }
    if (actors[0].id !== packet.target || actors[0].dead) return undefined;
    return { session:packet.session,sequence:packet.sequence,target:packet.target,world:packet.world,actors };
}

/** The receiver must explicitly arm a target; stray frames never start rendering. */
export class ObservationFrames {
    private target?: number;
    private session?: string;
    private leaseEnd = 0;
    private latest?: ObservationFrame;
    arm(session: string, target: number, now: number): boolean {
        if (!observationSessionId(session) || !observationFormId(target)) return false;
        this.session=session;this.target=target;this.leaseEnd=now+3000;this.latest=undefined;
        return true;
    }
    accept(raw: string, now: number): boolean {
        if (this.target===undefined || now>=this.leaseEnd) { this.clear(); return false; }
        const frame=decodeObservationFrame(raw);
        if (!frame || frame.session!==this.session || frame.target!==this.target || (this.latest && frame.sequence<=this.latest.sequence)) return false;
        this.latest=frame;this.leaseEnd=now+3000;return true;
    }
    read(now: number): ObservationFrame | undefined {
        if(now>=this.leaseEnd){this.clear();return undefined;}
        return this.latest ? { session:this.latest.session,sequence:this.latest.sequence,target:this.latest.target,world:this.latest.world,
            actors:this.latest.actors.map(a=>({ ...a,pos:a.pos.slice(),rot:a.rot.slice() })) } : undefined;
    }
    alive(now: number): boolean { return this.session!==undefined && now<this.leaseEnd; }
    clear(): void {this.session=undefined;this.target=undefined;this.leaseEnd=0;this.latest=undefined;}
}
