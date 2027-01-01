import { ActivateEvent, Actor, ContainerChangedEvent, Form, FormType, LockChangedEvent } from "skyrimPlatform";
import { ClientListener, CombinedController, Sp } from "./clientListener";
import { MsgType } from "../../messages";
import { getInventory, ownRemovals, packNetOnPlayer } from "../../sync/inventory";

// TODO: refactor this out
import { localIdToRemoteId } from "../../view/worldViewMisc";

import { LastInvService } from "./lastInvService";
import { RemoteServer } from "./remoteServer";
import { logError, logTrace } from "../../logging";
import { ConnectionMessage } from "../events/connectionMessage";
import { CustomPacketMessage } from "../messages/customPacketMessage";
import { ObjectReferenceEx } from "../../extensions/objectReferenceEx";
import { ServerLocks } from "../../view/serverLocks";
import { hasPaidUnlock } from "../../features/paidUnlocks";

// Skyrim's lockpicking game, and the Lockpick in Skyrim.esm.
const LOCKPICKING_MENU = "Lockpicking Menu";
const LOCKPICK = 0xa;

export class ActivationService extends ClientListener {
    constructor(private sp: Sp, private controller: CombinedController) {
        super();
        this.controller.on("activate", (e) => this.onActivate(e));
        this.controller.on("update", () => ObjectReferenceEx.refreshPickPermission());
        // The adventure prompt alone requests a robbery in the current UI.
        // This stays a client action; the server checks all reach and theft rules.
        (globalThis as any).__thornswoodRequestRobbery = (localTarget: number): boolean => {
            const target = localIdToRemoteId(localTarget);
            if (!target || target === 0x14) return false;
            this.controller.lookupListener(LastInvService).lastInv = getInventory(this.sp.Game.getPlayer() as Actor);
            this.controller.emitter.emit("sendMessage", {
                message: { t: MsgType.Activate, data: { caster: 0x14, target, isSecondActivation: false, robbery: true } },
                reliability: "reliable"
            });
            return true;
        };
        this.controller.on("lockChanged", (e) => this.onLockChanged(e));
        this.controller.on("menuOpen", (e) => {
            if (e.name === LOCKPICKING_MENU) {
                this.lockpickingRefrId = this.pressedLockedRefrId;
                this.lockpickingOwner = this.pressedLockedOwner;
                this.lockpicksAtOpen = this.lockpicksCarried();
                this.lockpicksPackAtOpen = packNetOnPlayer(LOCKPICK);
                this.lockpicksTold = 0;
            }
        });
        this.controller.on("menuClose", (e) => {
            if (e.name === LOCKPICKING_MENU) {
                this.tellUnheardBreaks();
                this.lockpickingRefrId = 0;
                this.lockpickingOwner = undefined;
            }
        });
        this.controller.on("containerChanged", (e) => this.onContainerChanged(e));
        this.controller.emitter.on("customPacketMessage", (e) => this.onCustomPacketMessage(e));
    }

    /*
      THORNSWOOD PATCH (Thornswood #4598). The server names the bases whose
      presses it answers before Skyrim may act on them, as
      { customPacketType: "serverFirstBases", bases: [runtime form ids],
        references?: [runtime placed form ids] }.
      Each packet replaces both lists. A placed reference can share its
      base with controls that still belong to the local game.
    */
    private onCustomPacketMessage(event: ConnectionMessage<CustomPacketMessage>) {
        let content: unknown;
        try {
            content = JSON.parse(event.message.contentJsonDump);
        } catch (e) {
            if (e instanceof SyntaxError) {
                // A parser error can quote the input too.
                logError(this, "onCustomPacketMessage failed to parse JSON");
                return;
            }
            throw e;
        }
        if (content === null || typeof content !== "object" || Array.isArray(content)) {
            return;
        }
        const packet = content as Record<string, unknown>;
        if (packet["customPacketType"] !== "serverFirstBases") {
            return;
        }
        const isFormIds = (value: unknown): value is number[] => Array.isArray(value) &&
          value.every((id) => Number.isInteger(id) && id > 0 && id <= 0xffffffff);
        const bases = packet["bases"];
        const references = packet["references"];
        if (!isFormIds(bases) || (references !== undefined &&
          (!isFormIds(references) || references.some((id) => id >= 0xff000000)))) {
            logError(this, "serverFirstBases expected a list of form ids");
            return;
        }
        ObjectReferenceEx.setServerFirstBases(bases, references);
        logTrace(this, "The server answers presses on", bases.length, "bases and", references?.length || 0, "placed references first");
    }

    /*
      THORNSWOOD (Thornswood #9062). The server keeps each lock
      (ServerLocks). When a lock it keeps shut opens in this game, Skyrim's
      lockpicking game was won or a key opened it, and the server is told,
      which opens it for everybody or says it is still locked. Either way the reference's activation is set again for
      its new lock: a locked one is Skyrim's until it opens, an open one
      waits for the server (ObjectReferenceEx.dealWithRef).
    */
    private onLockChanged(e: LockChangedEvent) {
        const refr = e.lockedObject;
        const base = refr ? refr.getBaseObject() : null;
        if (!refr || !base) {
            return;
        }
        const type = base.getType();
        if (type !== FormType.Door && type !== FormType.Container) {
            return;
        }
        ObjectReferenceEx.dealWithRef(refr, base as Form);
        if (refr.isLocked()) {
            return;
        }
        const localId = refr.getFormID();
        const refrId = localIdToRemoteId(localId);
        if (!refrId || ServerLocks.get(localId, refrId) !== true) {
            return;
        }
        this.controller.emitter.emit("sendMessage", {
            message: { t: MsgType.OpenLock, refrId },
            reliability: "reliable"
        });
        logTrace(this, `Told the server the lock on`, refrId.toString(16), `opened here`);
    }

    /*
      THORNSWOOD (Thornswood #9463). A lockpick that breaks in Skyrim's
      lockpicking game leaves this pack with no container to go to, and the
      server, which owns the pack, never heard of it: its next inventory
      handed the pick back, so picks never ran out. The server is told, with
      the reference whose lock was being worked, and takes the pick from its
      own copy.

      Only while the lockpicking menu is open. That menu does not put the
      game in menu mode, so the server's inventory is applied while it is
      open, and a pick the server took (one it spent for a break) leaves the
      pack here the same way, with no container to go to. Those are the
      apply's own and are taken off first (ownRemovals, Thornswood #9544),
      at every pick that leaves, menu or not, so each is matched with its
      own event: counted as breaks, each spend took another pick, one for
      every pack the server sent.
    */
    private onContainerChanged(e: ContainerChangedEvent) {
        if (!e.oldContainer || e.oldContainer.getFormID() !== 0x14 || e.newContainer) {
            return;
        }
        if (!e.baseObj || e.baseObj.getFormID() !== LOCKPICK || !(e.numItems > 0)) {
            return;
        }
        const broke = e.numItems - ownRemovals(LOCKPICK, e.numItems);
        if (broke <= 0) {
            return;
        }
        if (!this.lockpickingRefrId || !this.sp.Ui.isMenuOpen(LOCKPICKING_MENU)) {
            return;
        }
        this.tellBreaks(broke);
    }

    /*
      Breaking the last pick shuts the lockpicking menu, and the game can
      send menuClose before the containerChanged for that pick, when the
      menu is no longer open to count it (Thornswood #8598). The pack the
      game holds already lacks the pick by then, and nothing else takes a
      pick from it while the menu is open but the server's pack, whose moves
      are counted (packNetOnPlayer, Thornswood #9544), so every pick it lost
      since the menu opened, less what the server's pack took and plus what
      it gave, and was not told is told now. A containerChanged that comes
      after the close is not counted again.
    */
    private tellUnheardBreaks() {
        if (!this.lockpickingRefrId || this.lockpicksAtOpen < 0) {
            return;
        }
        const carried = this.lockpicksCarried();
        if (carried < 0) {
            return;
        }
        const byPack = packNetOnPlayer(LOCKPICK) - this.lockpicksPackAtOpen;
        const unheard = this.lockpicksAtOpen + byPack - this.lockpicksTold - carried;
        if (unheard > 0) {
            this.tellBreaks(unheard);
        }
    }

    private tellBreaks(count: number) {
        // Both characters might have the skill. Only the owner who
        // pressed this lock can be charged when the menu reports a break.
        if (!hasPaidUnlock("locks") || this.lockpickingOwner !== this.sp.storage["ownerModel"]) return;
        this.lockpicksTold += count;
        this.controller.emitter.emit("sendMessage", {
            message: { t: MsgType.BreakLockpick, refrId: this.lockpickingRefrId, count },
            reliability: "reliable"
        });
        logTrace(this, `Told the server`, count, `lockpick(s) broke on`, this.lockpickingRefrId.toString(16));
    }

    // The picks in this character's pack, or -1 when the pack cannot be read.
    private lockpicksCarried(): number {
        try {
            const pick = this.sp.Game.getFormEx(LOCKPICK);
            const player = this.sp.Game.getPlayer();
            return pick && player ? player.getItemCount(pick) : -1;
        } catch (e) {
            return -1;
        }
    }

    // The locked reference this character last pressed, and the one whose
    // lock the open lockpicking menu is working, with the picks carried when
    // it opened and the breaks told since (Thornswood #9463).
    private pressedLockedRefrId = 0;
    private pressedLockedOwner: unknown;
    private lockpickingRefrId = 0;
    private lockpickingOwner: unknown;
    private lockpicksAtOpen = -1;
    private lockpicksPackAtOpen = 0;
    private lockpicksTold = 0;

    // Thornswood #11283. Dismounts never come here. Match the owner's
    // MountAuthority policy and HorseRace exactly, excluding cart animals.
    private refusedRide(e: ActivateEvent, loading: boolean): boolean {
        const horse = this.sp.Actor.from(e.target);
        const race = horse?.getRace();
        if (!horse || !race || race.getFormID() !== this.sp.Race.getRace("HorseRace")?.getFormID() ||
            horse.isDead() || horse.isDisabled()) return false;
        const state = this.sp.getMountInteraction(horse.getFormID());
        if (!state?.rider && !state?.transitioning) {
            this.sp.Debug.notification(loading ? "Character skills are loading." : "Horse riding skill required.");
        }
        return true;
    }

    private onActivate(e: ActivateEvent & { isTeleportDoor?: boolean }) {
        const lastInvService = this.controller.lookupListener(LastInvService);
        lastInvService.lastInv = getInventory(this.sp.Game.getPlayer() as Actor);

        let caster = e.caster ? e.caster.getFormID() : 0;
        let target = e.target ? e.target.getFormID() : 0;

        if (!target || !caster) {
          return;
        }

        // Actors never have non-ff ids locally in skymp
        if (caster !== 0x14 && caster < 0xff000000) {
          return;
        }

        /*
          THORNSWOOD (Thornswood #10234). Skyrim gets a rider off when the
          horse answers this press, and an actor's own answer is blocked here
          (movementApply), so nothing did. Getting on needs the server's yes;
          getting off does not. The server hears of it when the rider is off
          (RemoteServer.reconcileMounts).
        */
        if (caster === 0x14 && target === this.controller.lookupListener(RemoteServer).currentMountForView(caster)) {
            this.sp.Game.getPlayer()!.dismount();
            logTrace(this, "Getting off the horse");
            return;
        }
        if (caster === 0x14) {
            const ride = hasPaidUnlock("ride");
            if (!ride && this.refusedRide(e, ride === undefined)) return;
        }

        target = localIdToRemoteId(target);
        if (!target) {
            logError(this, 'localIdToRemoteId returned 0 (target) in on(\'activate\')');
            return;
        }

        caster = localIdToRemoteId(caster);
        if (!caster) {
            logError(this, 'localIdToRemoteId returned 0 (caster) in on(\'activate\')');
            return;
        }

        const openState = e.target.getOpenState();

        // TODO: add this to skyrimPlatform.ts
        const enum OpenState {
            None,
            Open,
            Opening,
            Closed,
            Closing,
        }

        // A load door can be opening by the time this event reaches JS.
        // Missing that press leaves the server outside and it moves us back.
        // The lock check below still applies to load doors.
        if (!e.isTeleportDoor &&
            (openState === OpenState.Opening || openState === OpenState.Closing)) {
            logTrace(this, "Ignoring activation of door because it's already opening or closing");
            return;
        }

        /*
          While Skyrim is picking, the server is told nothing. Without Pick
          locks (#11279), dealWithRef has blocked the minigame. Send a plain
          press instead. LockLetsPress checks for the key, including a key
          on the far half of a load door, before telling the person why.

          THORNSWOOD (Thornswood #9062). The server keeps the lock now. A press
          on a reference it keeps locked that is open here carries the opening
          (openedLock), since the OpenLock message onLockChanged sent may
          arrive after it; the server opens the lock first if this character
          could have opened it, and otherwise refuses the press.

          A latched half of a load door goes through and stays locked.
        */
        const latched = ServerLocks.latched(e.target.getFormID(), target);
        if (e.target.isLocked() && !latched) {
            if (caster !== 0x14) return;
            this.pressedLockedRefrId = 0;
            this.pressedLockedOwner = undefined;
            const base = e.target.getBaseObject();
            if (!base || !ObjectReferenceEx.needsPickSkill(e.target, base.getType())) {
                this.pressedLockedRefrId = target;
                this.pressedLockedOwner = this.sp.storage["ownerModel"];
                return;
            }
            if (hasPaidUnlock("locks") === undefined) {
                this.sp.Debug.notification("Character skills are loading.");
                return;
            }
        }
        const openedLock = !e.target.isLocked() && ServerLocks.get(e.target.getFormID(), target) === true;

        const robbery = (globalThis as any).__thornswoodRobKeys === true ? false : undefined;
        this.controller.emitter.emit("sendMessage", {
            message: {
                t: MsgType.Activate,
                data: openedLock
                    ? { caster, target, isSecondActivation: false, openedLock, robbery }
                    : { caster, target, isSecondActivation: false, robbery }
            },
            reliability: "reliable"
        });

        logTrace(this, `Sent activation for caster=`, caster.toString(16), `and target=`, target.toString(16));
    }
};
