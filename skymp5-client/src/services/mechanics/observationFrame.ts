/** Server observation poses are separate from the ordinary world model. */
export interface ObservationPose {
    id: number;
    baseId: number;
    pos: number[];
    rot: number[];
    dead: boolean;
    appearance?: ObservationAppearance;
    outfit?: ObservationOutfit[];
    animation?: {animEventName:string;numChanges:number};
}
export interface ObservationAppearance {
    name: string; isFemale: boolean; raceId: number; weight: number;
    skinColor: number; hairColor: number; headpartIds: number[]; headTextureSetId: number;
    options: number[]; presets: number[]; tints: {texturePath: string; argb: number; type: number}[];
}
export interface ObservationOutfit {baseId:number;count:number;worn:boolean;wornLeft:boolean;}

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

const int32 = (n: unknown): n is number => typeof n === "number" && Number.isInteger(n) && n >= -0x80000000 && n <= 0xffffffff;
const visualForm = (n: unknown): n is number => observationFormId(n) && n < 0xff000000;
function appearance(value: any): ObservationAppearance | undefined {
    if (!value || typeof value.isFemale !== "boolean" || !visualForm(value.raceId) || typeof value.weight !== "number" || !Number.isFinite(value.weight) || value.weight<0 || value.weight>100 ||
        !int32(value.skinColor) || !int32(value.hairColor) || !Array.isArray(value.headpartIds) || value.headpartIds.length>32 || !value.headpartIds.every(visualForm) ||
        !(value.headTextureSetId===0||visualForm(value.headTextureSetId)) || !Array.isArray(value.options) || value.options.length!==19 || !value.options.every((n:any)=>Number.isFinite(n)&&Math.abs(n)<=100) ||
        !Array.isArray(value.presets)||value.presets.length!==4||!value.presets.every(int32)||!Array.isArray(value.tints)||value.tints.length>32) return undefined;
    const tints=[];
    for (const tint of value.tints) {
        if(!tint||typeof tint.texturePath!=="string"||tint.texturePath.length>200||!(/^[a-z0-9_ .\\/()-]+\.dds$/i.test(tint.texturePath))||tint.texturePath.includes("..")||!int32(tint.argb)||!Number.isInteger(tint.type)||tint.type<0||tint.type>255)return undefined;
        tints.push({texturePath:tint.texturePath,argb:tint.argb,type:tint.type});
    }
    return {name:"Stranger",isFemale:value.isFemale,raceId:value.raceId,weight:value.weight,skinColor:value.skinColor,hairColor:value.hairColor,
        headpartIds:value.headpartIds.slice(),headTextureSetId:value.headTextureSetId,options:value.options.slice(),presets:value.presets.slice(),tints};
}
function outfit(value:any): ObservationOutfit[]|undefined {
    if(!Array.isArray(value)||value.length>32)return undefined;
    const entries=[];
    for(const row of value){if(!row||!visualForm(row.baseId)||row.count!==1||typeof row.worn!=="boolean"||typeof row.wornLeft!=="boolean"||!(row.worn||row.wornLeft))return undefined;
        entries.push({baseId:row.baseId,count:1,worn:row.worn,wornLeft:row.wornLeft});}
    return entries;
}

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
        const pose:ObservationPose={ id:row.id,baseId:row.baseId,pos:row.pos.slice(),rot:row.rot.slice(),dead:row.dead };
        if(row.appearance!==undefined){const face=appearance(row.appearance);if(face)pose.appearance=face;}
        if(row.outfit!==undefined){const clothes=outfit(row.outfit);if(clothes)pose.outfit=clothes;}
        if(row.animation&&typeof row.animation.animEventName==="string"&&/^[a-z0-9_.* -]{1,100}$/i.test(row.animation.animEventName)&&
            Number.isInteger(row.animation.numChanges)&&row.animation.numChanges>=0&&row.animation.numChanges<=0xffffffff)
            pose.animation={animEventName:row.animation.animEventName,numChanges:row.animation.numChanges};
        actors.push(pose);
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
            actors:this.latest.actors.map(a=>JSON.parse(JSON.stringify(a)) as ObservationPose) } : undefined;
    }
    alive(now: number): boolean { return this.session!==undefined && now<this.leaseEnd; }
    clear(): void {this.session=undefined;this.target=undefined;this.leaseEnd=0;this.latest=undefined;}
}
