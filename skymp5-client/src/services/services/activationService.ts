import { ActivateEvent, Actor } from "skyrimPlatform";
import { ClientListener, CombinedController, Sp } from "./clientListener";
import { MsgType } from "../../messages";
import { getInventory } from "../../sync/inventory";

// TODO: refactor this out
import { localIdToRemoteId } from "../../view/worldViewMisc";

import { LastInvService } from "./lastInvService";
import { logError, logTrace } from "../../logging";
import { ConnectionMessage } from "../events/connectionMessage";
import { CustomPacketMessage } from "../messages/customPacketMessage";
import { ObjectReferenceEx } from "../../extensions/objectReferenceEx";

export class ActivationService extends ClientListener {
    constructor(private sp: Sp, private controller: CombinedController) {
        super();
        this.controller.on("activate", (e) => this.onActivate(e));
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
          THORNSWOOD PATCH. A locked door or chest is Skyrim's until it opens.

          dealWithRef leaves a locked reference unblocked on purpose so Skyrim
          runs its own handling and the lockpicking mini game appears. This
          function did not know that and sent the activation up anyway, and the
          server has no lock state at all, so its door branch simply opened the
          door. Both happened on the one press: the mini game came up and the
          door swung open behind it, and a load door pulled the person through.

          While it is locked the server is told nothing. The moment it is not,
          this sends as it always did and the server owns it again.
        */
        try {
            if (e.target.isLocked()) {
                logTrace(this, "Not announcing a locked reference; Skyrim has it until it is open");
                return;
            }
        } catch (_thornswoodLock) { }

        this.controller.emitter.emit("sendMessage", {
            message: {
                t: MsgType.Activate,
                data: { caster, target, isSecondActivation: false }
            },
            reliability: "reliable"
        });

        logTrace(this, `Sent activation for caster=`, caster.toString(16), `and target=`, target.toString(16));
    }
};
