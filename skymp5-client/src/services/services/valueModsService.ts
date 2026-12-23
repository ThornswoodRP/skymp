import { FormModel } from "../../view/model";
import { ClientListener, CombinedController, Sp } from "./clientListener";
import { RemoteServer } from "./remoteServer";

const kAppliedKey = "valueModsApplied";
const kEpsilon = 0.0001;

/*
  THORNSWOOD (Thornswood #9919). What scripts on the server hold on this
  person's values (Actor.ModActorValue; MpActor::GetValueModsDump): a frost
  spell's 50 off SpeedMult while it slows. No script runs in this game, so
  the server says the whole of it as [[name, sum], ...] each time it changes,
  and with the character, and this puts the difference between that and what
  this game already has on the character, with the game's own ModActorValue.

  In the order the server gives: Skyrim looks at SpeedMult again only when
  CarryWeight changes, and CarryWeight comes after it.

  What is applied is kept in storage, which outlives a reload of this script
  as the character does. A loaded save is a new character, with none on it.
*/
export class ValueModsService extends ClientListener {
  constructor(private sp: Sp, private controller: CombinedController) {
    super();
    this.controller.on("loadGame", () => { this.sp.storage[kAppliedKey] = {}; });
    this.controller.on("update", () => this.onUpdate());
  }

  private onUpdate(): void {
    const world = this.controller.lookupListener(RemoteServer).getWorldModel();
    const own = world.forms[world.playerCharacterFormIdx] as (FormModel | undefined);
    if (!own) {
      return;
    }
    const wanted = new Map<string, number>(own.valueMods || []);
    const applied = (this.sp.storage[kAppliedKey] || {}) as Record<string, number>;
    const names = Array.from(wanted.keys()).concat(
      Object.keys(applied).filter((name) => !wanted.has(name)));
    const changed = names.filter((name) =>
      Math.abs((wanted.get(name) || 0) - (applied[name] || 0)) >= kEpsilon);
    if (changed.length === 0) {
      return;
    }
    const player = this.sp.Game.getPlayer();
    if (!player) {
      return;
    }
    // One taken off with nothing left to say it: CarryWeight's still goes
    // last, as it went on.
    changed.sort((a, b) => Number(a === "CarryWeight") - Number(b === "CarryWeight"));
    const now = { ...applied };
    for (const name of changed) {
      const sum = wanted.get(name) || 0;
      player.modActorValue(name, sum - (applied[name] || 0));
      if (sum === 0) {
        delete now[name];
      } else {
        now[name] = sum;
      }
    }
    this.sp.storage[kAppliedKey] = now;
  }
}
