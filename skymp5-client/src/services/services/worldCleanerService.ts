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
    const left = (currentProtection || 0) + mod;
    if (left > 0) this.protection.set(actorId, left);
    else this.protection.delete(actorId);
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

  // Thornswood #11207. At the Whiterun gate the rider's move and
  // removal of the horse can arrive in either order. They share one
  // dismount request. A native transition or camera still using either
  // end is a reason to wait, regardless of the server's lease.
  private dismounts = new Map<number, { horse: number, at: number }>();
  private loadNumber = 0;

  mountBusy(id: number, detach = false): boolean {
    const state = this.sp.getMountInteraction(id);
    if (!state) return id === 0x14;
    const rider = state.rider || (state.horse ? id : 0);
    if (detach && rider && !state.transitioning) {
      const horse = rider === id ? state.horse : id;
      // The other end can already be free or riding a different horse.
      const other = rider === id ? state : this.sp.getMountInteraction(rider);
      if (other && other.horse === horse && !other.transitioning) {
        const now = Date.now();
        const previous = this.dismounts.get(rider);
        if (!previous || previous.horse !== horse || now < previous.at || now - previous.at >= 500) {
          const actor = this.sp.Actor.from(this.sp.Game.getFormEx(rider));
          if (actor) {
            this.dismounts.set(rider, { horse, at: now });
            try {
              actor.dismount();
            } catch (error) {
              // A native failure is not permission to move or delete the mount.
              logError(this, "Dismount", rider.toString(16), error);
            }
          }
        }
      }
    }
    return !!(rider || state.transitioning || state.camera);
  }

  // Keep the view's own protection through the last latent call. Another
  // view may already own a placed horse, or a new save may reuse its ID.
  retireView(id: number, hide: () => void | Promise<void>): void {
    const load = this.loadNumber;
    const release = () => this.modWcProtection(id, -1);
    const check = () => {
      try {
        if (load !== this.loadNumber || this.getWcProtection(id) > 1) return release();
        if (this.mountBusy(id, true)) {
          this.controller.once("update", next);
          return;
        }
        const work = hide();
        if (work) return work.then(release, error => { release(); throw error; });
        release();
      } catch (error) {
        release();
        throw error;
      }
    };
    const next = () => this.runPlaced(id, check);
    this.controller.once("update", next);
  }

  private onGameLoad() {
    this.loadNumber++;
    this.dismounts.clear();
    let player = this.sp.Game.getPlayer();
    if (!player) {
      return;
    }

    this.initialPos = ObjectReferenceEx.getPos(player);
    this.initialCellOrWorld = ObjectReferenceEx.getWorldOrCell(player);
  }

  private onUpdate() {
    if (this.dismounts.size) {
      const now = Date.now();
      this.dismounts.forEach(({ at }, rider) => {
        if (now < at || now - at >= 500) this.dismounts.delete(rider);
      });
    }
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

    if (actorId === 0x14 || actor.isDisabled() || actor.isDeleted() || this.mountBusy(actorId)) {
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
    const load = this.loadNumber;
    this.runPlaced(actorId, () => actor.disable(false).then(() => {
      if (load !== this.loadNumber) return;
      const ac = this.sp.Actor.from(this.sp.Game.getFormEx(actorId));
      if (!ac || this.isActorInDialogue(ac) || this.mountBusy(actorId)) {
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
