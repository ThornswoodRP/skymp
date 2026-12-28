import { ContainerChangedEvent, Potion } from "skyrimPlatform";
import { MsgType } from "../../messages";
import { getInventory, ownRemovals } from "../../sync/inventory";
import { ClientListener, CombinedController, Sp } from "./clientListener";

/*
  THORNSWOOD (Thornswood #10529). This person put a poison on their weapon.

  The game takes the bottle and marks the weapon in the hand with it, one use
  at a time. The server deals every blow, so it has to know which poison is on
  which weapon: until this it only took the bottle, and the next hit was a
  plain one.

  A bottle that leaves the pack for nowhere is on a blade when a weapon in the
  hand carries it. One the server's own pack took away is not (ownRemovals), and
  one thrown on the ground is on no blade. If the server refuses, it sends the
  pack back as it has it, with the bottle in it and the blade clean.
*/
export class BladePoisonService extends ClientListener {
  constructor(private sp: Sp, private controller: CombinedController) {
    super();
    this.controller.on("containerChanged", (e) => this.onContainerChanged(e));
  }

  private onContainerChanged(e: ContainerChangedEvent): void {
    if (!e.oldContainer || e.oldContainer.getFormID() !== 0x14 || e.newContainer) {
      return;
    }
    if (!e.baseObj || !(e.numItems > 0) || !Potion.from(e.baseObj)?.isPoison()) {
      return;
    }
    const poisonId = e.baseObj.getFormID();
    if (e.numItems - ownRemovals(poisonId, e.numItems) <= 0) {
      return;
    }
    const player = this.sp.Game.getPlayer();
    if (!player) {
      return;
    }
    const weapon = getInventory(player).entries.find((entry) =>
      entry.poisonId === poisonId && (entry.worn || entry.wornLeft));
    if (!weapon) {
      return;
    }
    this.controller.emitter.emit("sendMessage", {
      message: {
        t: MsgType.PoisonWeapon,
        poisonId,
        weaponId: weapon.baseId,
        isLeft: !!weapon.wornLeft,
      },
      reliability: "reliable",
    });
  }
}
