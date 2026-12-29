import { FormModel } from "../../view/model";
import { setShimmer } from "../../view/invisible";
import { ClientListener, CombinedController, Sp } from "./clientListener";
import { RemoteServer } from "./remoteServer";

const kShownKey = "invisibleShown";

/*
  THORNSWOOD (Thornswood #10550). Somebody invisible sees themselves as a
  shimmer for as long as the server says they are unseen, so they know the
  moment it ends. What others see of them is FormView's.

  What is shown is kept in storage, which outlives a reload of this script as
  the character does. A loaded save is a new character, and seen.
*/
export class InvisibleService extends ClientListener {
  constructor(private sp: Sp, private controller: CombinedController) {
    super();
    this.controller.on("loadGame", () => { this.sp.storage[kShownKey] = false; });
    this.controller.on("update", () => this.onUpdate());
  }

  private onUpdate(): void {
    const world = this.controller.lookupListener(RemoteServer).getWorldModel();
    const own = world.forms[world.playerCharacterFormIdx] as (FormModel | undefined);
    if (!own) {
      return;
    }
    const invisible = own.isInvisible === true;
    if (invisible === (this.sp.storage[kShownKey] === true)) {
      return;
    }
    const player = this.sp.Game.getPlayer();
    if (!player) {
      return;
    }
    this.sp.storage[kShownKey] = invisible;
    setShimmer(player, invisible);
  }
}
