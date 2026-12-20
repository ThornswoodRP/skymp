import { ObservationFrame, ObservationFrames, observationFormId, observationSessionId } from "./observationFrame";

/** A renderer owns a camera/input lease and can refuse unsupported scenes. */
export interface ObservationRenderer {
    begin(target: number, detached?: boolean, session?: string): boolean;
    render(frame: ObservationFrame): boolean;
    end(): void;
}

export type ObservationStopped = (session: string, reason: string) => void;

export class ObservationReceiver {
    private readonly frames = new ObservationFrames();
    private session?: string;
    private latestStart?: string;

    private readonly renderer?: ObservationRenderer;

    private readonly stopped?: ObservationStopped;
    constructor(renderer?: ObservationRenderer, stopped?: ObservationStopped) { this.renderer=renderer; this.stopped=stopped; }

    receive(raw: string, now: number): void {
        if (!this.renderer || typeof raw !== "string" || raw.length > 32768) return;
        let packet: any;
        try { packet = JSON.parse(raw); } catch (_) { return; }
        if (!packet || !observationSessionId(packet.session)) return;
        if (packet.customPacketType === "thornswoodObservationStart") {
            if (!observationFormId(packet.target) || (this.latestStart !== undefined &&
                (packet.session.length < this.latestStart.length ||
                 (packet.session.length === this.latestStart.length && packet.session <= this.latestStart)))) return;
            this.close("replaced", false);
            this.latestStart = packet.session;
            if (!this.frames.arm(packet.session, packet.target, now)) return;
            try {
                if (this.renderer.begin(packet.target, packet.detached === true, packet.session)) this.session = packet.session;
                else {
                    this.frames.clear();
                    this.renderer.end();
                    this.stopped?.(packet.session, "unavailable");
                }
            } catch (_) {
                this.frames.clear();
                try { this.renderer.end(); } catch (_) { /* driver owns its fail-safe restoration */ }
                this.stopped?.(packet.session, "unavailable");
            }
        } else if (packet.customPacketType === "thornswoodObservationEnd") {
            if (packet.session === this.session) this.close("server-ended", false);
        } else if (packet.customPacketType === "thornswoodObservationFrame" && this.session === packet.session) {
            if (!this.frames.accept(raw, now)) return;
            const frame = this.frames.read(now);
            try {
                if (!frame || !this.renderer.render(frame)) this.close("unavailable");
            } catch (_) { this.close("unavailable"); }
        }
    }

    update(now: number): void {
        if (this.session && !this.frames.alive(now)) this.close("lease-ended");
    }

    close(reason = "closed", notifyServer = true): void {
        const active = this.session;
        this.session = undefined;
        this.frames.clear();
        if (active && this.renderer) {
            try { this.renderer.end(); } catch (_) { /* driver owns its fail-safe restoration */ }
        }
        if (active && notifyServer) this.stopped?.(active, reason);
    }

    disconnect(): void {
        this.close("disconnected", false);
        this.latestStart = undefined;
    }
}
