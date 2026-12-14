// TODO: refactor this out
import { localIdToRemoteId } from "../../view/worldViewMisc";

import { FormType, HitEvent, storage } from "skyrimPlatform";
import { ClientListener, CombinedController, Sp } from "./clientListener";
import { MsgType } from "../../messages";
import { Hit } from "../messages/hitMessage";

export class HitService extends ClientListener {
    constructor(private sp: Sp, private controller: CombinedController) {
        super();
        controller.on('hit', (e) => this.onHit(e));

        // THORNSWOOD PATCH (Thornswood #9063). The attack each actor last
        // started, by the event its game played: the race's attack data
        // names its attacks by these events (RACE ATKE), and the server takes
        // the blow's damage multiplier and hand from the one the hit names.
        // The hit event says only whether a blow was a power attack or a
        // bash, and the animation messages are sent unreliably and only the
        // latest of each tick, so the hit carries its attack itself.
        const lastAttackEvents = this.lastAttackEvents;
        for (const pattern of ["attack*", "Attack*", "bash*"]) {
            this.sp.hooks.sendAnimationEvent.add({
                enter: () => { },
                leave: (ctx) => {
                    if (!ctx.animationSucceeded) {
                        return;
                    }
                    const event = ctx.animEventName.toLowerCase();
                    if (event.startsWith("attackstart") || event.startsWith("attackpowerstart") ||
                        event.startsWith("bashstart") || event.startsWith("bashpowerstart")) {
                        lastAttackEvents.set(ctx.selfId, ctx.animEventName);
                    }
                },
            }, 0, 0xffffffff, pattern);
        }
    }

    private onHit(e: HitEvent) {
        // TODO: add more logging in case of 'return'
        // TODO: allow non-weapon sources
        const aggressor = e.aggressor.getFormID();
        if (aggressor < 0xff000000 && aggressor !== 0x14) return; // all skymp npcs are FF+

        if (aggressor >= 0xff000000) {
            // TODO: make host service
            const hosted = storage['hosted'];
            let alreadyHosted = false;
            if (Array.isArray(hosted)) {
                const remoteId = localIdToRemoteId(aggressor);
                if (hosted.includes(remoteId) || hosted.includes(remoteId + 0x100000000)) {
                    alreadyHosted = true;
                }
            }

            if (!alreadyHosted) {
              return;
            }
        }

        const base = e.target.getBaseObject();
        const type = base?.getType();

        if (type === FormType.Static || type === FormType.MovableStatic) {
            return;
        }

        const isWeapon = this.sp.Weapon.from(e.source);
        const isSpell = !isWeapon && this.sp.Spell.from(e.source);
        const isScroll = !isWeapon && !isSpell && this.sp.Scroll.from(e.source);

        if (!isWeapon && !isSpell && !isScroll) {
            return;
        }

        // prevent double hit that happens for some reason with magic projectiles
        if (isSpell || isScroll) {
            const aggressorId = e.aggressor.getFormID();
            const now = Date.now();

            const lastHitTime = this.recentMagicHits.get(aggressorId);
            if (lastHitTime && now - lastHitTime < 100) {
                return;
            }

            this.recentMagicHits.set(aggressorId, now);
        }

        if (aggressor === 0x14 && isWeapon) {
            this.controller.emitter.emit("flushPlayerEquipment");
        }
        this.controller.emitter.emit("sendMessage", {
            message: { t: MsgType.OnHit, data: this.getHitData(e) },
            reliability: "reliable"
        });
    }

    private getHitData(e: HitEvent): Hit {
        const hitData: Hit = {
            aggressor: localIdToRemoteId(e.aggressor.getFormID()),
            isBashAttack: e.isBashAttack,
            isHitBlocked: e.isHitBlocked,
            isPowerAttack: e.isPowerAttack,
            isSneakAttack: e.isSneakAttack,
            projectile: e.projectile ? e.projectile.getFormID() : 0,
            source: e.source ? e.source.getFormID() : 0,
            target: localIdToRemoteId(e.target.getFormID())
        }
        const attackEvent = this.lastAttackEvents.get(e.aggressor.getFormID());
        if (attackEvent !== undefined && this.sp.Weapon.from(e.source)) {
            hitData.attackEvent = attackEvent;
        }
        // THORNSWOOD PATCH (Thornswood #4507). The killmoves this game judges
        // fit for the swing, by Skyrim's own condition code. The server plays
        // the first that fits only when the hit's death goes through, on every
        // machine near the target (KillMoves.cpp in skymp5-server).
        if (this.sp.Weapon.from(e.source) && !e.isBashAttack && !e.isHitBlocked) {
            const sp = this.sp as unknown as SpKillMoves;
            if (typeof sp.getFittingKillMoves === "function") {
                const killMoves = sp.getFittingKillMoves(e.aggressor.getFormID(), e.target.getFormID(), e.isPowerAttack);
                if (killMoves.length > 0) {
                    hitData.killMoves = killMoves;
                }
            }
        }
        return hitData;
    }

    private recentMagicHits: Map<number, number> = new Map();
    private lastAttackEvents: Map<number, string> = new Map();
}

// Thornswood's Skyrim Platform call (KillMoveApi.cpp in skyrim-platform),
// which the published typings this client builds against do not have
interface SpKillMoves {
    getFittingKillMoves?: (attackerFormId: number, targetFormId: number, isPowerAttack: boolean) => number[];
}
