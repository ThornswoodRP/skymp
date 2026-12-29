// TODO: refactor this out
import { getViewFromStorage, localIdToRemoteId } from "../../view/worldViewMisc";

import { FormType, HitEvent, storage, WardHitEvent, WeaponType } from "skyrimPlatform";
import { ClientListener, CombinedController, Sp } from "./clientListener";
import { MsgType } from "../../messages";
import { Hit } from "../messages/hitMessage";

export class HitService extends ClientListener {
    constructor(private sp: Sp, private controller: CombinedController) {
        super();
        controller.on('hit', (e) => this.onHit(e));
        controller.on('wardHit', (e) => this.onWardHit(e));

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

            if (!alreadyHosted && !this.isServerNpcShotAtMe(e)) {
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
        const isStaff = !isWeapon && !isSpell && !isScroll && this.isHeldStaffEnchantment(e);

        if (!isWeapon && !isSpell && !isScroll && !isStaff) {
            return;
        }

        if (!isWeapon && this.isSameLanding(e)) {
            return;
        }

        if (aggressor === 0x14 && isWeapon) {
            this.controller.emitter.emit("flushPlayerEquipment");
        }
        this.controller.emitter.emit("sendMessage", {
            message: { t: MsgType.OnHit, data: this.getHitData(e) },
            reliability: "reliable"
        });
    }

    // THORNSWOOD (Thornswood #10535). A spell reached a ward. In this game the
    // ward may swallow it whole, and then nobody is hit. The server holds
    // every ward and says what comes through, so it is told all the same.
    // Where the game reports the hit too, it is the same landing.
    private onWardHit(e: WardHitEvent) {
        if (!e.caster || !e.target || !e.spell) {
            return;
        }
        this.onHit({
            aggressor: e.caster,
            target: e.target,
            source: e.spell,
            projectile: null as unknown as HitEvent["projectile"],
            isPowerAttack: false,
            isSneakAttack: false,
            isBashAttack: false,
            isHitBlocked: false,
        });
    }

    // THORNSWOOD (Thornswood #10192). An arrow a server NPC shot, or a spell
    // it cast (Thornswood #10536), hit this game's own character. The server
    // has the NPC do it and every game plays that; whether the shot gets past
    // the walls and the people between, and whether its target stepped aside,
    // only the target's own game knows, so it tells the server. One at anybody else is theirs to tell of.
    private isServerNpcShotAtMe(e: HitEvent): boolean {
        if (e.target.getFormID() !== 0x14 || e.isBashAttack ||
            !getViewFromStorage()?.isServerNpcCopy(e.aggressor.getFormID())) {
            return false;
        }
        const weapon = this.sp.Weapon.from(e.source);
        if (!weapon) {
            // A spell, or the enchantment a staff casts (Thornswood #10536).
            // The game reports a stream and an explosion without a projectile.
            return !!this.sp.Spell.from(e.source) || this.isHeldStaffEnchantment(e);
        }
        const type = weapon.getWeaponType();
        return !!e.projectile && (type === WeaponType.Bow || type === WeaponType.Crossbow);
    }

    // THORNSWOOD PATCH (Thornswood #9591). A staff casts its enchantment, and
    // its bolt names that enchantment as the hit's source, never the staff.
    // Only the enchantment of a staff in the aggressor's hands is a hit of
    // its own: the server checks the same and refuses any other.
    private isHeldStaffEnchantment(e: HitEvent): boolean {
        const enchantment = this.sp.Enchantment.from(e.source);
        const actor = this.sp.Actor.from(e.aggressor);
        if (!enchantment || !actor) {
            return false;
        }
        return [false, true].some((leftHand) => {
            const weapon = actor.getEquippedWeapon(leftHand);
            return weapon !== null && weapon.getWeaponType() === WeaponType.Staff &&
                weapon.getEnchantment()?.getFormID() === enchantment.getFormID();
        });
    }

    // THORNSWOOD PATCH (Thornswood #9918). Whether this is a hit already sent.
    // The game reports one landing of a spell on one target several times over
    // in the same moment: once for each of the spell's effects that takes
    // hold (MagicTarget::AddTarget) and once more for the projectile itself.
    // Everybody else an area spell catches is reported in that same moment
    // too, so a report is a repeat only for the same aggressor, target and
    // spell. By the aggressor alone, only the first one caught was hurt.
    private isSameLanding(e: HitEvent): boolean {
        const now = Date.now();
        this.recentMagicHits.forEach((time, key) => {
            if (now - time >= 100) {
                this.recentMagicHits.delete(key);
            }
        });
        const landing = [e.aggressor, e.target, e.source].map((form) => form.getFormID().toString(16)).join(" ");
        if (this.recentMagicHits.has(landing)) {
            return true;
        }
        this.recentMagicHits.set(landing, now);
        return false;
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

    private recentMagicHits: Map<string, number> = new Map();
    private lastAttackEvents: Map<number, string> = new Map();
}

// Thornswood's Skyrim Platform call (KillMoveApi.cpp in skyrim-platform),
// which the published typings this client builds against do not have
interface SpKillMoves {
    getFittingKillMoves?: (attackerFormId: number, targetFormId: number, isPowerAttack: boolean) => number[];
}
