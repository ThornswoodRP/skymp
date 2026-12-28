import { ClientListener, CombinedController, Sp } from "./clientListener";
import { NiPoint3 } from "../../sync/movement";
import { ObjectReferenceEx } from "../../extensions/objectReferenceEx";
import { Actor } from "skyrimPlatform";
import { logError, logTrace } from "../../logging";

export class WorldCleanerService extends ClientListener {
  constructor(private sp: Sp, private controller: CombinedController) {
    super();
    this.controller.on("update", () => this.onUpdate());
    this.controller.emitter.on("gameLoad", () => this.onGameLoad());
  }

  modWcProtection(actorId: number, mod: number): void {
    const currentProtection = this.protection.get(actorId);
    this.protection.set(actorId, currentProtection ? currentProtection + mod : mod);
  }

  getWcProtection(actorId: number): number {
    return this.protection.get(actorId) || 0;
  }

  // Thornswood #10617. A view can change during any latent native call.
  // Only the next operation on that same placed ID needs to wait. Callers
  // look the actor up again when their turn starts.
  private pending = new Map<number, Promise<void>>();

  runPlaced(actorId: number, action: () => void | Promise<void>): void {
    const tail = this.pending.get(actorId);
    let work: void | Promise<void>;
    try {
      work = tail ? tail.then(action) : action();
    } catch (error) {
      logError(this, "Placed actor", actorId.toString(16), error);
      return;
    }
    if (!work) return;

    const done = work.catch(error => logError(this, "Placed actor", actorId.toString(16), error));
    this.pending.set(actorId, done);
    done.then(() => {
      if (this.pending.get(actorId) === done) this.pending.delete(actorId);
    });
  }

  private onGameLoad() {
    let player = this.sp.Game.getPlayer();
    if (!player) {
      return;
    }

    this.initialPos = ObjectReferenceEx.getPos(player);
    this.initialCellOrWorld = ObjectReferenceEx.getWorldOrCell(player);
  }

  private onUpdate() {
    this.processOneActor();
  }

  private processOneActor() {
    const pc = this.sp.Game.getPlayer();
    if (pc === null) {
      return;
    }

    const actor = this.sp.Game.findRandomActor(
      pc.getPositionX(),
      pc.getPositionY(),
      pc.getPositionZ(),
      8192
    );
    if (actor === null) {
      return;
    }

    const actorId = actor.getFormID();

    const currentProtection = this.protection.get(actorId) || 0;
    if (currentProtection > 0 || this.pending.has(actorId)) {
      return;
    }

    if (actorId === 0x14 || actor.isDisabled() || actor.isDeleted()) {
      return;
    }

    if (this.isActorInDialogue(actor)) {
      // Deleting actor in dialogue crashes Skyrim
      // https://github.com/skyrim-multiplayer/issue-tracker/issues/13
      this.sayRemoved(actor, "in dialogue, so moved to 0, 0, 0 and hidden");
      this.runPlaced(actorId, () => actor.setPosition(0, 0, 0));
      actor.disableNoWait(true); // Seems to not crash
      return;
    }

    // Keep vanila pre-placed bodies, but delete player bodies
    if (actor.isDead() && actorId < 0xff000000) {
      actor.blockActivation(true);
      return;
    }

    const pos = ObjectReferenceEx.getPos(actor);
    const cellOrWorld = ObjectReferenceEx.getWorldOrCell(actor);

    const chickenRace = 0xa919d;

    // We discovered anomaly chickens that fail to Disable if we load game near to them
    // Refs: 106C22, 106C23
    if (actorId < 0xff000000 && actor.getRace()?.getFormID() === chickenRace) {
      if (this.initialPos && ObjectReferenceEx.getDistanceNoZ(pos, this.initialPos) < 4096) {
        if (cellOrWorld === this.initialCellOrWorld) {
          if (this.isActorInDialogue(actor)) {
            return;
          }
          logTrace(this, `Deleting chicken anomaly`, actorId.toString(16));
          this.sayRemoved(actor, "a chicken placed where the game loaded");
          actor.killSilent(null);
          actor.blockActivation(true);
          actor.disableNoWait(false);
          actor.setAlpha(0, false);
          return;
        }
      }
    }

    this.sayRemoved(actor, "not the server's");
    this.runPlaced(actorId, () => actor.disable(false).then(() => {
      const ac = this.sp.Actor.from(this.sp.Game.getFormEx(actorId));
      if (!ac || this.isActorInDialogue(ac)) {
        return;
      }
      // THORNSWOOD PATCH (Thornswood #8886). A kept NPC's view takes a
      // disabled placed reference as its own, and disable is latent: one the
      // server's copy took while it was being switched off is the server's
      // now, and is not deleted under it.
      if (this.getWcProtection(actorId) > 0) {
        return;
      }
      ac.delete();
    }));
  }

  // THORNSWOOD PATCH (Thornswood #8169, #7947). The cleaner removed every
  // actor it took and said nothing, so a report of somebody flashing into a
  // room could not be matched to anything: Thornswood's front log is the log a
  // tester's session sends, and this file wrote only to the console. Each
  // removal now leaves one note in storage, which the front writes to its log
  // when it changes. `n` counts every removal since the game started, so a
  // note the front did not see between two lines still shows as a gap.
  private sayRemoved(actor: Actor, why: string) {
    this.removedCount += 1;
    let base = 0;
    let name = "";
    let cell = 0;
    let pos: number[] = [];
    try {
      base = actor.getBaseObject()?.getFormID() || 0;
      name = actor.getDisplayName() || "";
      cell = actor.getParentCell()?.getFormID() || 0;
      pos = [actor.getPositionX(), actor.getPositionY(), actor.getPositionZ()].map((v) => Math.round(v));
    } catch (e) {
      name = name || "(could not be read: " + e + ")";
    }
    this.sp.storage["worldCleanerRemoved"] = JSON.stringify({
      n: this.removedCount,
      id: actor.getFormID().toString(16),
      base: base.toString(16),
      name,
      cell: cell.toString(16),
      pos,
      why,
    });
  }

  private isActorInDialogue(ac: Actor) {
    return ac.isInDialogueWithPlayer() || ac.getDialogueTarget() !== null;
  }

  private protection = new Map<number, number>();
  private removedCount = 0;
  private initialPos?: NiPoint3;
  private initialCellOrWorld?: number;
}
