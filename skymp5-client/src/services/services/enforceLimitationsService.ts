import { GameLoadEvent } from "../events/gameLoadEvent";
import { ClientListener, CombinedController, Sp } from "./clientListener";

/*
  THORNSWOOD (Thornswood #6712). SAVING OFF, WAITING LEFT ON.

  Upstream turned both off with Game.setInChargen(true, true, false). The
  second argument, abDisableWaiting, is what refused every bed testers tried
  on Main with "You cannot sleep in this location". Read from the game's own
  code (SkyrimSE.exe 1.6.1170): SetInChargen keeps its three flags in one
  byte of the player (+0xB0A: saving 1, waiting 2, the controls message 4),
  and the one check every bed press and every Wait key press go through
  (Address Library id 40443) answers that waiting bit with sNoSleepInCell,
  "You cannot sleep in this location", for a bed and sNoWaitInCell for the
  Wait key, the same lines it gives a room flagged Can't Wait. So the bed
  was refused before the person lay down, in every room.

  Hours are kept from being skipped where they would be skipped, at the
  Sleep/Wait picker's OK: Skyrim Platform's GameplayMenuUnpaused cancels it
  in a live world and says that time passes for everyone
  (platform_lib/SleepWaitChoice.h). So waiting is left on and that is the
  one place that rule lives. Saving stays off: a character lives on the
  server, never in a save.
*/
export class EnforceLimitationsService extends ClientListener {
    constructor(private sp: Sp, private controller: CombinedController) {
        super();
        controller.once("update", () => this.onceUpdate());
        controller.emitter.on("gameLoad", (e) => this.onGameLoad(e));
    }

    private onceUpdate() {
        this.sp.Game.setInChargen(true, false, false);
    }

    private onGameLoad(event: GameLoadEvent) {
        this.sp.Game.setInChargen(true, false, false);
    }
}
