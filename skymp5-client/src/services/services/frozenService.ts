import { FormModel } from "../../view/model";
import { ClientListener, CombinedController, Sp } from "./clientListener";
import { RemoteServer } from "./remoteServer";

const kAppliedKey = "frozenApplied";

/*
  THORNSWOOD (Thornswood #10534). The server says when a spell freezes this
  person and when they are free again (isFrozen; SpellHolds on the server).
  The game's own Paralysis effect does nothing here (ParalysisLeftToServer in
  skyrim-platform): it would hold them for the spell's whole time, from the
  moment the projectile lands in this game.

  Frozen, they stand where they are: no step, and the swing or the spell they
  had begun ends. The server refuses what they would strike or cast.

  What is applied is kept in storage, which outlives a reload of this script
  as the character does. A loaded save is a new character, and free.
*/
export class FrozenService extends ClientListener {
  constructor(private sp: Sp, private controller: CombinedController) {
    super();
    this.controller.on("loadGame", () => { this.sp.storage[kAppliedKey] = false; });
    this.controller.on("update", () => this.onUpdate());
  }

  private onUpdate(): void {
    const world = this.controller.lookupListener(RemoteServer).getWorldModel();
    const own = world.forms[world.playerCharacterFormIdx] as (FormModel | undefined);
    if (!own) {
      return;
    }
    const frozen = own.isFrozen === true;
    if (frozen === (this.sp.storage[kAppliedKey] === true)) {
      return;
    }
    const player = this.sp.Game.getPlayer();
    if (!player) {
      return;
    }
    this.sp.storage[kAppliedKey] = frozen;
    if (frozen) {
      player.interruptCast();
      this.sp.Debug.sendAnimationEvent(player, "attackStop");
    }
    player.setActorValue("Paralysis", frozen ? 1 : 0);
    // Somebody down is held by DeathService, which lets them go as they rise.
    if (frozen || !own.isDead) {
      player.setDontMove(frozen);
    }
  }
}
