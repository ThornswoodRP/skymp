import { TrapHitEvent } from "skyrimPlatform";
import { ClientListener, CombinedController, Sp } from "./clientListener";
import { MsgType } from "../../messages";

// THORNSWOOD (Thornswood #8991). A trap hurts by its own script: the game
// raises a trap hit on the trap when its moving part touches somebody
// (TrapHitBase's OnTrapHitStart and OnTrapHit), and that script takes the
// damage with ProcessTrapHit. The server runs the trap's scripts but has no
// physics, so it never learned that a swinging axe had touched anybody and
// the axe went through people doing nothing.
//
// The game that saw the touch is the person's own: when the person the trap
// touched is this game's own, it tells the server which trap and which kind
// of hit (TrapHitMessage). The server raises the hit on the trap's script
// there, which then takes the damage the way the game's own script says.
export class TrapHitService extends ClientListener {
    constructor(private sp: Sp, private controller: CombinedController) {
        super();
        this.controller.on("trapHit", (e) => this.onTrapHit(e));
    }

    private onTrapHit(e: TrapHitEvent) {
        const player = this.sp.Game.getPlayer();
        if (!player || !e.trap || !e.target) {
            return;
        }
        if (e.target.getFormID() !== player.getFormID()) {
            return;
        }

        this.controller.emitter.emit("sendMessage", {
            message: {
                t: MsgType.TrapHit,
                trapId: e.trap.getFormID(),
                kind: e.kind
            },
            reliability: "reliable"
        });
    }
}
