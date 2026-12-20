import { ObservationFrame, ObservationFrames, observationFormId, observationSessionId } from "./observationFrame";

/** A native implementation must own an isolated scene, camera and input lease.
 * There is deliberately no fallback to the player's active camera or world. */
export interface DetachedObservationRenderer {
    begin(target: number): boolean;
    render(frame: ObservationFrame): boolean;
    end(): void;
}

export class ObservationReceiver {
    private readonly frames = new ObservationFrames();
    private session?: string;
    private latestStart?: string;

    private readonly renderer?: DetachedObservationRenderer;

    constructor(renderer?: DetachedObservationRenderer) { this.renderer=renderer; }

    receive(raw: string, now: number): void {
        if (!this.renderer || typeof raw !== "string" || raw.length > 32768) return;
        let packet: any;
        try { packet = JSON.parse(raw); } catch (_) { return; }
        if (!packet || !observationSessionId(packet.session)) return;
        if (packet.customPacketType === "thornswoodObservationStart") {
            if (!observationFormId(packet.target) || (this.latestStart !== undefined &&
                (packet.session.length < this.latestStart.length ||
                 (packet.session.length === this.latestStart.length && packet.session <= this.latestStart)))) return;
            this.close();
            this.latestStart = packet.session;
            if (!this.frames.arm(packet.session, packet.target, now)) return;
            try {
                if (this.renderer.begin(packet.target)) this.session = packet.session;
                else {
                    this.frames.clear();
                    this.renderer.end();
                }
            } catch (_) {
                this.frames.clear();
                try { this.renderer.end(); } catch (_) { /* driver owns its fail-safe restoration */ }
            }
        } else if (packet.customPacketType === "thornswoodObservationEnd") {
            if (packet.session === this.session) this.close();
        } else if (packet.customPacketType === "thornswoodObservationFrame" && this.session === packet.session) {
            if (!this.frames.accept(raw, now)) return;
            const frame = this.frames.read(now);
            try {
                if (!frame || !this.renderer.render(frame)) this.close();
            } catch (_) { this.close(); }
        }
    }

    update(now: number): void {
        if (this.session && !this.frames.alive(now)) this.close();
    }

    close(): void {
        const active = this.session !== undefined;
        this.session = undefined;
        this.frames.clear();
        if (active && this.renderer) {
            try { this.renderer.end(); } catch (_) { /* driver owns its fail-safe restoration */ }
        }
    }

    disconnect(): void {
        this.close();
        this.latestStart = undefined;
    }
}
