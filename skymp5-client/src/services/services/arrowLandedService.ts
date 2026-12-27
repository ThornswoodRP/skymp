import { ArrowLandedEvent } from "skyrimPlatform";
import { ClientListener, CombinedController, Sp } from "./clientListener";
import { MsgType } from "../../messages";
import { WorldView } from "../../view/worldView";
import { logTrace } from "../../logging";

// THORNSWOOD (Thornswood #8993). Every game drew its own arrows: the
// shooter's from the shot, everyone else's from replaying the shooter's bow,
// and each landed where that game's own physics put it, so no two screens
// had the same arrows lying around, and an arrow picked up on one screen
// stayed on the others.
//
// Now a person's arrow that comes to rest in the world is taken away on
// every screen as it lands, and the shooter's own game tells the server
// where it lies (ArrowLandedMessage). The server puts that one arrow there
// for everybody, as an item anybody near can pick up once
// (MpActor::PlaceLandedArrow). An arrow in a body is not told about and
// stays as the game has it.
//
// Thornswood #10192. An arrow an NPC the server runs shot is taken away on
// every screen too, and none is put down for it: each game drew its own, and
// the server gives nobody the arrows an NPC shoots. The arrows of an NPC a
// game runs itself stay as each game draws them.
export class ArrowLandedService extends ClientListener {
    constructor(private sp: Sp, private controller: CombinedController) {
        super();
        this.controller.on("arrowLanded", (e) => this.onArrowLanded(e));
    }

    private onArrowLanded(e: ArrowLandedEvent) {
        const player = this.sp.Game.getPlayer();
        if (!player || !e.shooter) {
            return;
        }
        const shooterId = e.shooter.getFormID();
        const mine = shooterId === player.getFormID();
        const worldView = this.controller.lookupListener(WorldView);
        const drawnHere = mine || (shooterId >= 0xff000000 &&
            (worldView.isPersonCopy(shooterId) || worldView.isServerNpcCopy(shooterId)));
        if (!drawnHere) {
            return;
        }

        if (e.projectile) {
            e.projectile.disable(false);
            e.projectile.delete();
        }

        if (!mine) {
            return logTrace(this, "Took away somebody else's landed arrow", shooterId.toString(16));
        }

        // Thornswood #8569. A spell's arrow-type projectile has no ammo
        // behind it, so there is no item for the server to put down:
        // taking it away above is all there is to do.
        if (!e.ammo) {
            return logTrace(this, "Took away my spell's landed projectile");
        }

        this.controller.emitter.emit("sendMessage", {
            message: {
                t: MsgType.ArrowLanded,
                ammoId: e.ammo.getFormID(),
                pos: [e.x, e.y, e.z],
                rot: [e.angleX, e.angleY, e.angleZ]
            },
            reliability: "reliable"
        });
    }
}
