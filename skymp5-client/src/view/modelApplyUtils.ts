import { ObjectReference, Game, FormType, TextureSet, NetImmerse } from "skyrimPlatform";
import { Inventory, applyInventory } from "../sync/inventory";
import { ObjectReferenceEx } from "../extensions/objectReferenceEx";
import { ServerLocks } from "./serverLocks";
import { logError, logTrace } from "../logging";
import { SetNodeScaleEntry, SetNodeTextureSetEntry } from "src/services/messages/createActorMessage";

// For 0xff000000+ used from FormView
// For objects from master files used directly from remoteServer.ts
// THORNSWOOD (Thornswood #8582). A destructible reference's stage as the
// server keeps it (MpObjectReference::DamageObject): Papyrus numbering, 0
// while undamaged, and the damage it has taken.
export interface DestructionModel {
  stage: number;
  damage: number;
}

export class ModelApplyUtils {
  /*
    THORNSWOOD (Thornswood #8582). The server owns a destructible
    reference's damage, so a hanging oil lamp an arrow broke is broken, and
    an oil pool it set alight burns, in every game near it, not only in the
    game of the one who shot. This game shows the server's stage with the
    game's own destruction: DamageObject puts the reference through each
    stage up to it, with the stage's model, explosion and debris, and
    ClearDestruction mends it when the server says it is whole again.

    The damage this game has put on each reference is remembered so only the
    rest is added. A reference this game holds undamaged (one that streamed
    in again) has had none put on it. One already at or past the server's
    stage (the shooter's own game, which broke it first) is left as it is.
  */
  private static destructionApplied = new Map<number, number>();

  static applyModelDestruction(refr: ObjectReference, destruction: DestructionModel | undefined): void {
    const id = refr.getFormID();
    const stage = destruction && Number.isFinite(destruction.stage) ? destruction.stage : 0;
    const damage = destruction && Number.isFinite(destruction.damage) ? destruction.damage : 0;
    const localStage = refr.getCurrentDestructionStage();
    if (stage <= 0) {
      ModelApplyUtils.destructionApplied.delete(id);
      if (localStage > 0) {
        refr.clearDestruction();
      }
      return;
    }
    if (localStage >= stage) {
      ModelApplyUtils.destructionApplied.set(id, damage);
      return;
    }
    const applied = localStage > 0 ? (ModelApplyUtils.destructionApplied.get(id) ?? 0) : 0;
    ModelApplyUtils.destructionApplied.set(id, damage);
    const missing = damage - applied;
    if (missing > 0) {
      refr.damageObject(missing).catch((e) => {
        logError("ModelApplyUtils", `damageObject failed for ${id.toString(16)}:`, e);
      });
    }
  }

  /*
    THORNSWOOD (Thornswood #9062). The server keeps each lock
    (MpObjectReference::HasLock), so a lock one person picked is open in
    every game and stays open over a restart. This game shows the server's
    lock with the game's own Lock, and notes what the server said
    (ServerLocks), so that when the lock opens here (the lockpicking game
    was won, or a key opened it) ActivationService can tell the server and
    send the press with it. Null or absent: the server keeps no lock here
    at all, and the game's own is left as it is.
  */
  static applyModelIsLocked(refr: ObjectReference, remoteId: number, isLocked: boolean | null | undefined): void {
    const id = refr.getFormID();
    if (typeof isLocked !== "boolean") {
      ServerLocks.set(id, remoteId, null);
      return;
    }
    // Before Lock, so the lockChanged it raises finds the server's lock.
    ServerLocks.set(id, remoteId, isLocked);
    if (refr.isLocked() !== isLocked) {
      refr.lock(isLocked, false);
      // Reapply the lockpicking gate even if a lockChanged event is delayed.
      const base = refr.getBaseObject();
      if (base) {
        ObjectReferenceEx.dealWithRef(refr, base);
      }
    }
  }

  // THORNSWOOD (Thornswood #9062). A latch on this half of a load door
  // (ServerLocks): its activation is set again, blocked while it is latched.
  static applyModelLockLatch(refr: ObjectReference, remoteId: number, latch: boolean | undefined): void {
    const id = refr.getFormID();
    if (ServerLocks.latched(id, remoteId) === !!latch) {
      return;
    }
    ServerLocks.setLatch(id, remoteId, !!latch);
    const base = refr.getBaseObject();
    if (base) {
      ObjectReferenceEx.dealWithRef(refr, base);
    }
  }

  // THORNSWOOD (Thornswood #9672). The lock's level when a script on the
  // server set it, so this game's lockpicking is as hard as the server's
  // lock. Absent while the lock keeps its plugin's level.
  static applyModelLockLevel(refr: ObjectReference, level: number | undefined): void {
    if (typeof level !== "number" || !Number.isInteger(level)) {
      return;
    }
    if (refr.getLockLevel() !== level) {
      refr.setLockLevel(level);
      // A guard can turn a key-only door into a pickable lock (#11279).
      const base = refr.isLocked() && refr.getBaseObject();
      if (base) ObjectReferenceEx.dealWithRef(refr, base);
    }
  }

  static applyModelInventory(refr: ObjectReference, inventory: Inventory) {
    applyInventory(refr, inventory, false, true);
  }

  // This door has a parent activator. It must still go through applyModelIsOpen.
  static readonly parentDoorBaseId = 0x6f703;

  static doorStateMatches(state: number, isOpen: boolean): boolean {
    // 1 open, 2 opening, 3 shut, 4 closing. Unknown states need SetOpen.
    return isOpen ? state === 1 || state === 2 : state === 3 || state === 4;
  }

  static applyModelIsOpen(refr: ObjectReference, isOpen: boolean) {
    // See also objectReferenceEx.ts
    const base = refr.getBaseObject();
    const needsParent = base?.getFormID() === ModelApplyUtils.parentDoorBaseId;
    if (base?.getType() === FormType.Door && !needsParent) {
      // FormView reapplies the server state while the door is visible.
      // Let an animation already heading to that state finish on its own.
      if (ModelApplyUtils.doorStateMatches(refr.getOpenState(), isOpen)) {
        return;
      }
    }
    refr.setOpen(isOpen);

    // TODO: add more activators to support more cells
    const parentActivatorId = 0x460ca;

    if (needsParent) {
      const openOrOpening = [1, 2].includes(refr.getOpenState());
      if (openOrOpening) {
        if (!isOpen) {
          refr.activate(ObjectReference.from(Game.getForm(parentActivatorId)), false);
        }
      }
      if (!openOrOpening) {
        if (isOpen) {
          refr.activate(ObjectReference.from(Game.getForm(parentActivatorId)), false);
        }
      }
    }
  }

  static applyModelIsDisabled(refr: ObjectReference, disabled: boolean): void {
    const wasDisabled: boolean = refr.isDisabled();
    if (wasDisabled == disabled) {
      return;
    }

    if (disabled) {
      refr.disable(false);
    } else {
      refr.enable(true);
    }
  }

  /*
    THORNSWOOD PATCH (Thornswood #2328). Harvested and disabled are decided
    together for a reference from a master file.

    A tree or flora is harvested by its own flag, so for those the two are
    separate. Everything else is shown harvested by being disabled
    (applyModelIsHarvested below), so for those both flags are about the same
    one state. remoteServer.ts applied them one after the other: the harvested
    step saw a reference the server holds disabled (and this game already had
    disabled, from the last time it streamed) as harvested, and with
    isHarvested false it enabled it. Enable and Disable are latent (isLatent
    in skyrim-platform's FunctionsDump.txt, run later through the Papyrus VM,
    VmCall), so the disabled step then still read isDisabled() true, saw
    nothing to do, and the queued enable brought the reference back. The
    other way round did the same to a harvested item: the harvested step left
    it disabled and the disabled step, told false, enabled it.

    So for those references it is one decision: harvested goes through the
    harvested step, which disables it as before; otherwise the disabled flag
    alone says whether it is on. Each reference gets at most one enable or
    disable from here.
  */
  static applyModelIsHarvestedAndDisabled(refr: ObjectReference, isHarvested: boolean, isDisabled: boolean): void {
    if (!ModelApplyUtils.showsHarvestedByDisabled(refr)) {
      ModelApplyUtils.applyModelIsHarvested(refr, isHarvested);
      ModelApplyUtils.applyModelIsDisabled(refr, isDisabled);
      return;
    }
    if (isHarvested) {
      ModelApplyUtils.applyModelIsHarvested(refr, true);
      return;
    }
    ModelApplyUtils.applyModelIsDisabled(refr, isDisabled);
  }

  // Not a tree or flora: applyModelIsHarvested shows it harvested by disabling it.
  private static showsHarvestedByDisabled(refr: ObjectReference): boolean {
    const base = refr.getBaseObject();
    if (!base) {
      return false;
    }
    const t = base.getType();
    return t != FormType.Tree && t != FormType.Flora;
  }

  static applyModelIsHarvested(refr: ObjectReference, isHarvested: boolean) {
    const base = refr.getBaseObject();
    if (base) {
      const t = base.getType();
      if (t == FormType.Tree || t == FormType.Flora) {
        /*
          THORNSWOOD PATCH (Thornswood #2382). The flag, and nothing else.

          ObjectReference.SetHarvested is SKSE's native: it sets or clears
          kFlag_Harvested at once and queues TaskInterface::UpdateHarvestModel,
          the engine's own swap between the picked and unpicked model (SKSE64
          PapyrusObjectReference.cpp). So it already draws the flora the way the
          server says. Upstream also disabled the reference and enabled it again
          to make it draw, and for a harvest asked a random NPC to activate it
          (findRandomActor, up to 20 tries), which handed that NPC the produce.
          The disable and enable brought back a flora the server holds disabled
          when it was made unharvested in the same stream (#2328's harness), and
          a reference's enabled state is the disabled flag's alone.
        */
        if (refr.isHarvested() !== isHarvested) {
          refr.setHarvested(isHarvested);
        }
      } else {
        const wasHarvested = refr.isDisabled();
        if (isHarvested != wasHarvested) {
          if (isHarvested) {
            const id = refr.getFormID();
            refr.disable(false).then(() => {
              const restoredRefr = ObjectReference.from(Game.getFormEx(id));
              if (restoredRefr && !restoredRefr.isDisabled()) {
                restoredRefr.delete();
                // Deletion takes time, so in practice this would be called a lot of times
              }
            });
          } else {
            refr.enable(true);
          }
        }
      }
    }
  }

  static applyModelNodeTextureSet(refr: ObjectReference, setNodeTextureSet?: SetNodeTextureSetEntry[]) {
    if (setNodeTextureSet) {
      setNodeTextureSet.forEach(element => {
        const firstPerson = false;

        const textureSet = TextureSet.from(Game.getFormEx(element.textureSetId));
        if (textureSet !== null) {
          NetImmerse.setNodeTextureSet(refr, element.nodeName, textureSet, firstPerson);
          logTrace("ModelApplyUtils", refr.getFormID().toString(16), `Applied texture set`, element.textureSetId.toString(16), `to`, element.nodeName);
        } else {
          logError("ModelApplyUtils", refr.getFormID().toString(16), `Failed to apply texture set`, element.textureSetId.toString(16), `to`, element.nodeName);
        }
      });
    }
  }

  static applyModelNodeScale(refr: ObjectReference, setNodeScale?: SetNodeScaleEntry[]) {
    if (setNodeScale) {
      setNodeScale.forEach(element => {
        const firstPerson = false;
        NetImmerse.setNodeScale(refr, element.nodeName, element.scale, firstPerson);
        logTrace("ModelApplyUtils", refr.getFormID().toString(16), `Applied node scale`, element.scale, `to`, element.nodeName);
      });
    }
  }
}
