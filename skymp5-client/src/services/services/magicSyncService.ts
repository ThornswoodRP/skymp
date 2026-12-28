// TODO: refactor this out
import { localIdToRemoteId, remoteIdToLocalId } from "../../view/worldViewMisc";

// @ts-expect-error (TODO: Remove in 2.10.0)
import { SpellCastEvent, Actor, printConsole, Game, getAnimationVariablesFromActor, ActorAnimationVariables, SpellType, SlotType, EquippedItemType } from 'skyrimPlatform'
import { ClientListener, CombinedController, Sp } from './clientListener';
import { logTrace } from '../../logging';

import { MsgType } from "../../messages";
import { SpellCastMsgData, SpellCastMessage } from "../messages/spellCastMessage";
import { UpdateAnimVariablesMessageMsgData } from "../messages/updateAnimVariablesMessage";

const isBow = (type: number) =>
    type === EquippedItemType.Bow || type === EquippedItemType.Crossbow;

export class MagicSyncService extends ClientListener {
    // THORNSWOOD (Thornswood #10532). A stream that heals its caster (Healing,
    // Grand Healing). Its owner reports health during the stream.
    isCastingHealing(): boolean {
        return this.isHealingStream(SpellType.Left) || this.isHealingStream(SpellType.Right);
    }

    private isHealingStream(source: number): boolean {
        const cast = this.activeConcentrationCasts.get(source);
        return cast !== undefined && this.healingSpells.has(cast.spell);
    }

    // Whether one of the spell's effects restores the health of whoever casts
    // it, and not of those around: MagicRestoreHealth, Skyrim.esm.
    private healsCaster(event: SpellCastEvent): boolean {
        const spell = event.spell;
        const restoresHealth = this.sp.Keyword.from(Game.getFormEx(0x1ceb0));
        if (!spell || !restoresHealth) return false;
        const onSelf = 0;
        for (let i = 0; i < spell.getNumEffects(); ++i) {
            const effect = spell.getNthEffectMagicEffect(i);
            if (effect && effect.getDeliveryType() === onSelf &&
                spell.getNthEffectArea(i) === 0 && effect.hasKeyword(restoresHealth)) {
                return true;
            }
        }
        return false;
    }

    constructor(private sp: Sp, private controller: CombinedController) {
        super();
        // Older Platform runtimes do not expose the native concentration state.
        this.getActiveConcentrationSpell = (sp as Sp & {
            getActiveConcentrationSpell?: (actorId: number, source: number) => number;
        }).getActiveConcentrationSpell;
        this.controller.on("update", () => this.onUpdate());
        this.controller.on("spellCast", (e) => this.onSpellCast(e));
        this.controller.emitter.on("connectionAccepted", () => this.activeConcentrationCasts.clear());

        const self = this;


        this.sp.hooks.sendAnimationEvent.add({
            enter: (ctx) => { },
            leave: (ctx) => {
                self.onSendAnimationEventLeave(ctx);
            }
        }, this.playerId, this.playerId);
    }

    private onUpdate() {
        this.endReleasedConcentrationCasts();
        // THORNSWOOD (Thornswood #9495). A shot between the two regular
        // samples needs its own aim. The animation hook only sets a flag.
        // Read the graph and send from update, never on the hook thread.
        const released = this.shotReleased;
        this.shotReleased = false;
        const now = Date.now();
        if (!released && now - this.lastSendUpdateAnimationVariables <= this.sendUpdateAnimationVariablesRateMs) {
            return;
        }

        // THORNSWOOD PATCH (Thornswood #1032). This already runs in update, so
        // the variables are read and sent here. It used to wrap this in a
        // once('update'), which subscribed to and unsubscribed from the update
        // event twice a second for as long as a spell or a staff was in hand.
        const ac = Game.getPlayer();

        if (!ac || !this.needsAnimationVariables(ac, released)) {
            return;
        }
        this.lastSendUpdateAnimationVariables = now;

        const animVariables = this.getAnimationVariablesFromActorConverted(ac.getFormID());

        this.controller.emitter.emit("sendMessage", {
            message: { t: MsgType.UpdateAnimVariables, data: this.getUpdateAnimVariablesEventData(ac, animVariables) },
            reliability: "reliable"
        });
    }

    private onSpellCast(event: SpellCastEvent) {
        const isInterruptCast = false;

        const msg: SpellCastMsgData = this.getSpellCastEventData(event, isInterruptCast);
        if (event.caster.getFormID() === this.playerId) {
            // The server checks the worn robe before accepting a cast.
            // Bound conjuration may already have replaced the spell in the
            // hand, so send its cast before reporting the summoned weapon.
            if (!(event as SpellCastEvent & { isBoundWeapon?: boolean }).isBoundWeapon) {
                this.controller.emitter.emit("flushPlayerEquipment");
            }
        }

        this.controller.emitter.emit("sendMessage", {
            message: { t: MsgType.SpellCast, data: msg },
            reliability: "reliable"
        });

        // The native cast source can stop while the same spell stays equipped.
        // Keep each running stream until Skyrim has actually stopped that caster.
        if ((event as SpellCastEvent & { isConcentration?: boolean }).isConcentration &&
            event.caster.getFormID() === this.playerId && this.getActiveConcentrationSpell) {
            if (this.healsCaster(event)) {
                this.healingSpells.add(msg.spell);
            }
            this.activeConcentrationCasts.set(msg.castingSource, msg);
        } else {
            this.lastSpellCastEventMsg = msg;
        }
    }

    private endReleasedConcentrationCasts() {
        const read = this.getActiveConcentrationSpell;
        if (!read) return;

        this.activeConcentrationCasts.forEach((cast, source) => {
            if (read(this.playerId, source) === cast.spell) return;
            this.activeConcentrationCasts.delete(source);
            this.sendCastStop(cast);
        });
    }

    private sendCastStop(cast: SpellCastMsgData) {
        const stop: SpellCastMsgData = {
            ...cast,
            interruptCast: true,
            actorAnimationVariables: this.getAnimationVariablesFromActorConverted(remoteIdToLocalId(cast.caster)),
        };
        this.controller.emitter.emit("sendMessage", {
            message: { t: MsgType.SpellCast, data: stop },
            reliability: "reliable"
        });
    }

    private onSendAnimationEventLeave(ctx: { animEventName: string, animationSucceeded: boolean }) {

        if (ctx.animationSucceeded &&
            (ctx.animEventName === "attackRelease" || ctx.animEventName === "crossbowAttackStart")) {
            this.shotReleased = true;
        }
        if (!this.lastSpellCastEventMsg || !this.isInteraptSpellCastAnim(ctx.animEventName)) {
            return;
        }

        this.controller.once('update', () => {
            const cast = this.lastSpellCastEventMsg;
            if (!cast) return;
            this.lastSpellCastEventMsg = null;
            this.sendCastStop(cast);
        });

    }

    private getSpellCastEventData(e: SpellCastEvent, isInterruptCast: boolean): SpellCastMsgData {
        const spellCastData: SpellCastMsgData = {
            caster: localIdToRemoteId(e.caster.getFormID(), true),
            // @ts-expect-error (TODO: Remove in 2.10.0)
            target: e.target ? localIdToRemoteId(e.target.getFormID(), true) : 0,
            spell: e.spell ? e.spell.getFormID() : 0,
            interruptCast: isInterruptCast,
            // @ts-expect-error (TODO: Remove in 2.10.0)
            isDualCasting: e.isDualCasting,
            // @ts-expect-error (TODO: Remove in 2.10.0)
            castingSource: e.castingSource,
            // @ts-expect-error (TODO: Remove in 2.10.0)
            aimAngle: e.aimAngle,
            // @ts-expect-error (TODO: Remove in 2.10.0)
            aimHeading: e.aimHeading,
            actorAnimationVariables: this.getAnimationVariablesFromActorConverted(e.caster.getFormID()),
            // THORNSWOOD PATCH (Thornswood #2848): what this machine gave the
            // cast's own effects (setCastDurationEvery, setCastDurationSchool
            // for Thornswood #9823). The server decides
            // what everybody else's gives them. Not in the npm typings this
            // client builds against, hence the cast.
            durationMult: typeof (e as any).durationMult === 'number' ? (e as any).durationMult : 1,
        }
        return spellCastData;
    }

    private getAnimationVariablesFromActorConverted(actorId: number) {
        const animVars = getAnimationVariablesFromActor(actorId);
        const booleans: ArrayBuffer = animVars.booleans;
        const floats: ArrayBuffer = animVars.floats;
        const integers: ArrayBuffer = animVars.integers;
        return {
            booleans: Array.from(new Uint8Array(booleans)),
            floats: Array.from(new Uint8Array(floats)),
            integers: Array.from(new Uint8Array(integers)),
        }
    }

    private getUpdateAnimVariablesEventData(ac: Actor, animVariables: ActorAnimationVariables): UpdateAnimVariablesMessageMsgData {
        const animVarsData: UpdateAnimVariablesMessageMsgData = {
            actorRemoteId: localIdToRemoteId(ac.getFormID(), true),
            actorAnimationVariables: animVariables,
        }
        return animVarsData;
    }

    private isInteraptSpellCastAnim(animEventName: string): boolean {
        const eventName = animEventName.toLowerCase();
        return eventName === "mlh_equipped_event" || eventName === "mrh_equipped_event";
    };

    private isSpellCastAnim(animEventName: string): boolean {
        const eventName = animEventName.toLowerCase();

        const isSpellCastAnimForLeftHand = eventName === "mlh_spellaimedconcentrationstart" || eventName === "mlh_spellaimedstart" || eventName === "mlh_spellready_event" ||
            eventName === "mlh_spellrelease_event" || eventName === "mlh_equipped_event";

        const isSpellCastAnimForRightHand = eventName === "mrh_spellaimedconcentrationstart" || eventName === "mrh_spellaimedstart" || eventName === "mrh_spellready_event" ||
            eventName === "mrh_spellrelease_event" || eventName === "mrh_equipped_event";

        return isSpellCastAnimForLeftHand || isSpellCastAnimForRightHand;
    };

    private needsAnimationVariables(ac: Actor, released: boolean): boolean {
        if (!released) {
            if (ac.getEquippedSpell(SpellType.Left) || ac.getEquippedSpell(SpellType.Right)) {
                return true;
            }

            if (ac.getEquippedSpell(SpellType.Voise) || ac.getEquippedSpell(SpellType.Instant)) {
                return true;
            }
        }

        const leftHandEquipmentType = ac.getEquippedItemType(SlotType.Left);
        const rightHandEquipmentType = ac.getEquippedItemType(SlotType.Right);

        // The same graph carries AimPitchCurrent, AimHeadingCurrent and
        // both BowAimOffset values for a drawn bow or crossbow.
        if (isBow(rightHandEquipmentType) || isBow(leftHandEquipmentType)) {
            return ac.isWeaponDrawn();
        }
        if (released) {
            return false;
        }

        if (leftHandEquipmentType === 9 || leftHandEquipmentType === EquippedItemType.Staff ||
            rightHandEquipmentType === 9 || rightHandEquipmentType === EquippedItemType.Staff) {
            return true;
        }

        return false;
    }

    private shotReleased = false;
    private playerId = 0x14;
    private sendUpdateAnimationVariablesRateMs = 500;
    private lastSpellCastEventMsg: SpellCastMsgData | null = null;
    private activeConcentrationCasts = new Map<number, SpellCastMsgData>();
    private healingSpells = new Set<number>();
    private getActiveConcentrationSpell?: (actorId: number, source: number) => number;
    private lastSendUpdateAnimationVariables: number = 0;
}
