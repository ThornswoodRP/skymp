import { ClientListener, Sp, CombinedController } from "./clientListener";

export class BlockedAnimationsService extends ClientListener {
    constructor(private sp: Sp, private controller: CombinedController) {
        super();

        const blockedAnims: string[] = [];

        // Thornswood #9057: a hook script, run on the game thread that sends
        // the event, so the game does not wait for this thread.
        blockedAnims.forEach(blockedAnim => {
            this.sp.hooks.sendAnimationEvent.add(
                "function enter(ctx) { ctx.animEventName = ''; }",
                0x14, 0x14, blockedAnim);
        });
    }
};
