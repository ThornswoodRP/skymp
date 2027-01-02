import { Actor, ActorBase, Cell, WorldSpace, Form, FormType, Game, ObjectReference, once, printConsole, storage, TESModPlatform, worldPointToScreenPoint } from "skyrimPlatform";
import type { NiPoint3 } from "../sync/movement";
// @ts-expect-error Thornswood's Skyrim Platform call (ShotAimApi.cpp in skyrim-platform)
import { setShotTarget } from "skyrimPlatform";
import { Animation, setDefaultAnimsDisabled, applyAnimation } from "../sync/animation";
import { Appearance, applyAppearance } from "../sync/appearance";
import { isBadMenuShown, applyEquipment, applyHands, Equipment } from "../sync/equipment";
import { RespawnNeededError } from "../lib/errors";
import { FormModel } from "./model";
import { applyMovement, inDriverSeat } from "../sync/movementApply";
import { setActorValuePercentage } from "../sync/actorvalues";
import { SpawnProcess } from "./spawnProcess";
import { ObjectReferenceEx } from "../extensions/objectReferenceEx";
import { FormTypeEx } from "../extensions/formTypeEx";
import { PlayerCharacterDataHolder } from "./playerCharacterDataHolder";
import { getMovement } from "../sync/movementGet";
import { lastTryHost, tryHost } from "./hostAttempts";
import { ModelApplyUtils } from "./modelApplyUtils";
import { NameTag } from "./nameTag";
import { kShimmerWithin, setShimmer } from "./invisible";
import { setCastsQuietly } from "./quietCasting";
import { serverIdToLocalId } from "./worldViewMisc";
import { SpApiInteractor } from "../services/spApiInteractor";
import { WorldCleanerService } from "../services/services/worldCleanerService";
import { RemoteServer } from "../services/services/remoteServer";
import { GamemodeUpdateService } from "../services/services/gamemodeUpdateService";

// TEMPORARY Thornswood #8486: measure corrections until the three clocks can be retired.
/*
  THORNSWOOD (Thornswood #8486). WHAT THE GAME CHANGED THAT THE SERVER OWNS.

  A view puts the server's state back over the game's own on three clocks
  (FormView.openEveryMs, harvestedEveryMs, moveEveryMs): upstream added them
  in 2020 as "attempts to fix the problem with displaying harvested/open
  state" (skymp #15), and nobody ever measured what the game changes that
  they put back. Until that is known they cannot be taken out at a cause.

  So each clock, when it finds the game's state different from what this
  view last set, leaves a note: what it was (open, enabled, harvested,
  moved), the reference and its base, what the game had and what the server
  has, the cell, whether it is under the crosshair and the nearest other
  actor. A matching open/close event replaces that guess with the kind of
  cause the game supplied. Nothing is noted for the first time a state is
  set or after the server changed it. Every correction adds to the count.
  Keep one note per view, reference and kind, plus the first matched door
  event if it came later. The notes are kept in storage (the last
  VIEW_CORRECTIONS_KEPT, each with its count n from the start of the game),
  and the front plugin writes each new one to its log, which a session sends.

  It only reads, and a read that throws is noted as such; it never throws
  into the update.
*/
export const VIEW_CORRECTIONS_KEY = "viewStateCorrections";
export const VIEW_CORRECTIONS_COUNT_KEY = "viewStateCorrectionCount";
export const VIEW_CORRECTIONS_KEPT = 20;

export interface DoorEvent {
  view: FormView;
  model: FormModel;
  changes: number;
  at: number;
  opened: boolean;
  cause: "self" | "actor" | "none" | "reference";
}

function countViewCorrection(): number {
  // Skyrim Platform returns a function for a missing key. Adding 1 to
  // that produced text, which the front skips for both notes and counts.
  const count = storage[VIEW_CORRECTIONS_COUNT_KEY];
  const next = typeof count === "number" && Number.isSafeInteger(count) && count >= 0 &&
    count < Number.MAX_SAFE_INTEGER ? count + 1 : 1;
  storage[VIEW_CORRECTIONS_COUNT_KEY] = next;
  return next;
}

export function noteViewCorrection(what: string, refr: ObjectReference, remote: number, had: unknown, server: unknown,
  extra?: Record<string, unknown>): void {
  try {
    const n = countViewCorrection();
    const note: Record<string, unknown> = { n, what, id: refr.getFormID().toString(16), remote: remote.toString(16) };
    try {
      note.base = (refr.getBaseObject()?.getFormID() || 0).toString(16);
      note.cell = (refr.getParentCell()?.getFormID() || 0).toString(16);
      note.loaded = refr.is3DLoaded();
      note.crosshair = PlayerCharacterDataHolder.getCrosshairRefId() === refr.getFormID();
      const near = !extra?.doorEvent && Game.findClosestActor(refr.getPositionX(), refr.getPositionY(), refr.getPositionZ(), 300);
      if (near && near.getFormID() !== refr.getFormID()) {
        note.near = near.getFormID().toString(16);
        note.nearBase = (near.getBaseObject()?.getFormID() || 0).toString(16);
      }
    } catch (e) {
      note.readFailed = true;
    }
    note.had = had;
    note.server = server;
    if (extra) {
      Object.assign(note, extra);
    }
    const kept = storage[VIEW_CORRECTIONS_KEY];
    const list: string[] = Array.isArray(kept) ? (kept as string[]).slice() : [];
    list.push(JSON.stringify(note));
    while (list.length > VIEW_CORRECTIONS_KEPT) {
      list.shift();
    }
    storage[VIEW_CORRECTIONS_KEY] = list;
  } catch (e) {
    // A note is a measurement; it never stops the view.
  }
}
// END TEMPORARY Thornswood #8486

export class FormView {
  constructor(private remoteRefrId?: number, private readonly isCloneView = false) { }

  /*
    THORNSWOOD (Thornswood #6254). Whether this view has anything to do this
    frame. FormViewArray asked every view on every frame, changed or not, and
    an unchanged NPC cost a dozen calls into the game a frame for nothing
    (test-6254-form-view-visits.js counts them). A view is now updated when:

    - the server said something about the form since its last update
      (FormModel.numChanges, written by RemoteServer.changed);
    - its last update left something to finish: not spawned or not ready
      yet, its reference not loaded, a door not dealt with, an outfit or an
      animation not put on yet, or a return before the end;
    - it moves with this game rather than the server: the reference under
      the crosshair, a form the gamemode's neighbour scripts read (they are
      written to run every frame), or this game starting or stopping
      hosting it;
    - a local check is due: open every 133 ms, harvested and enabled every
      666 ms, and movement every 2 s. For an ordinary door or dropped item
      a matching local state finishes the check here. Only a server-hosted
      item takes another move after its initial placement.

    A person's face and name over the head follow the camera, so those are
    drawn every frame on their own (drawEachFrame).
  */
  wants(model: FormModel, now: number): boolean {
    if (!this.settled || (model.numChanges || 0) !== this.seenChanges) {
      return true;
    }
    if (this.refrId && PlayerCharacterDataHolder.getCrosshairRefId() === this.refrId) {
      return true;
    }
    if (this.isHostedHere() !== this.wasHostedHere) {
      return true;
    }
    const gamemodeUpdateService = SpApiInteractor.getControllerInstance().lookupListener(GamemodeUpdateService);
    if (gamemodeUpdateService.hasNeighborWork(model)) {
      return true;
    }
    if (model.movement && !model.placedTransform && (!this.item || model.isHostedByOther)
        && now - this.movState.lastApply > FormView.moveEveryMs) {
      return true;
    }
    const checkOpen = this.opens && now - this.lastOpenApply > FormView.openEveryMs;
    const checkEnabled = now - this.lastHarvestedApply > FormView.harvestedEveryMs;
    if (!checkOpen && !checkEnabled) {
      return false;
    }

    // THORNSWOOD (#6254, #8486). A settled door or dropped item needs only
    // these reads. A missing or replaced reference, or any drift, still goes
    // through update for load handling, correction notes and the actual change.
    if (!this.plainDoor && !this.item) {
      return true;
    }
    const refr = ObjectReference.from(Game.getFormEx(this.refrId));
    if (!refr || (this.item && refr.getBaseObject()?.getFormID() !== model.baseId)) {
      return true;
    }
    if (model.movement) {
      const world = PlayerCharacterDataHolder.getWorldOrCell();
      if (world && world !== model.movement.worldOrCell) {
        return true;
      }
    }
    if (checkOpen && !ModelApplyUtils.doorStateMatches(refr.getOpenState(), !!model.isOpen)) {
      return true;
    }
    if (checkEnabled && refr.isDisabled() !== this.objectDisabled(model)) {
      return true;
    }
    if (checkOpen) {
      this.lastOpenApply = now;
      this.takeDoorEvent();
    }
    if (checkEnabled) this.lastHarvestedApply = now;
    return false;
  }

  update(model: FormModel): void {
    // THORNSWOOD (Thornswood #6254). See wants(). Settled again only by an
    // update that runs to the end with nothing left over (applyAll).
    this.settled = false;
    this.seenChanges = model.numChanges || 0;

    // Other players mutate into PC clones when moving to another location
    if (model.movement) {
      if (!this.lastWorldOrCell)
        this.lastWorldOrCell = model.movement.worldOrCell;
      if (this.lastWorldOrCell !== model.movement.worldOrCell) {
        printConsole(
          `[1] worldOrCell changed, destroying FormView ${this.lastWorldOrCell.toString(
            16
          )} => ${model.movement.worldOrCell.toString(16)}`
        );
        this.lastWorldOrCell = model.movement.worldOrCell;
        this.destroy();
        this.refrId = 0;
        this.appearanceBasedBaseId = 0;
        return;
      }
    }



    // Don't spawn dead actors if not already
    if (model.isDead) {
      if (this.refrId === 0) {
        return;
      }
    }

    // Players with different worldOrCell should be invisible
    if (model.movement) {
      // THORNSWOOD (Thornswood #6254). Read once a frame for every view
      // (PlayerCharacterDataHolder.updateData, before WorldView updates
      // them), not three calls into the game for each view.
      const worldOrCell = PlayerCharacterDataHolder.getWorldOrCell();
      if (
        worldOrCell !== 0 &&
        model.movement.worldOrCell !== worldOrCell
      ) {
        this.destroy();
        this.refrId = 0;
        return;
      }
    }

    // Apply appearance before base form selection to prevent double-spawn
    if (model.appearance || (!model.appearance && this.appearanceState.appearance)) {
      if (
        !this.appearanceState.appearance ||
        model.numAppearanceChanges !== this.appearanceState.lastNumChanges
      ) {

        // Both non-null
        if (model.appearance && this.appearanceState.appearance) {
          const modelAppearanceCopy: Appearance = JSON.parse(JSON.stringify(model.appearance));
          const stateAppearanceCopy: Appearance = JSON.parse(JSON.stringify(this.appearanceState.appearance));
          modelAppearanceCopy.name = "";
          stateAppearanceCopy.name = "";
          const equalWithoutNames = JSON.stringify(modelAppearanceCopy) === JSON.stringify(stateAppearanceCopy);

          if (equalWithoutNames) {
            // Change name inplace
            const refr = ObjectReference.from(Game.getFormEx(this.refrId));
            // THORNSWOOD (Thornswood #8933): the name goes on the reference
            // only, which is what the game shows for them. Their base carries
            // the local character's base id once their tints are applied
            // (applyTints, setFormIdUnsafe), and a script call reaches a form
            // by its id, so getBaseObject().setName here renamed the local
            // character: a tester's own skills page and container tab read
            // the name of the other person in their party.
            refr?.setDisplayName(model.appearance.name, true);
            // THORNSWOOD (Thornswood #7476): the tag over their head was
            // written with the old name when it was made. The server sends
            // a name alone when this game may now see a different one (a
            // stranger became a friend), so the tag says it where they stand.
            this.nameTag?.setName(model.appearance.name);
            //printConsole("Appearance updated, changing name inplace");
          } else {
            // Force re-apply appearance on the next getAppearanceBasedBase call
            this.appearanceBasedBaseId = 0;
            //printConsole("Appearance updated");
          }
        } else {
          // Force re-apply appearance on the next getAppearanceBasedBase call
          this.appearanceBasedBaseId = 0;
          //printConsole("Appearance updated");
        }

        this.appearanceState.appearance = model.appearance || null;
        this.appearanceState.lastNumChanges = model.numAppearanceChanges as number;
      }
    }

    const refId =
      model.refrId && model.refrId < 0xff000000 ? model.refrId : undefined;
    if (refId) {
      if (this.refrId !== refId) {
        this.destroy();
        this.refrId = model.refrId as number;
        this.ready = true;
        // Dealt with below, on the frame its reference is loaded.
        this.dealtWith = false;
      }
    } else {
      let templateChain = model.templateChain;

      // There is no place for random/leveling in 1-sized chain
      // Just spawn an NPC, do not generate a temporary TESNPC form
      if (templateChain?.length === 1) {
        templateChain = undefined;
      }

      // TODO: getLeveledBase crashes too often ATM
      let base = null; //Game.getFormEx(this.getLeveledBase(templateChain));
      if (base === null) {
        base = Game.getFormEx(model.baseId || NaN);
      }
      if (base === null) {
        base = Game.getFormEx(this.getAppearanceBasedBase());
      }
      if (base === null) {
        return;
      }

      let refr = ObjectReference.from(Game.getFormEx(this.refrId));

      let respawnRequired = false;
      if (!refr) {
        respawnRequired = true;
      } else if (!refr.getBaseObject()) {
        respawnRequired = true;
      } else if ((refr.getBaseObject() as Form).getFormID() !== base.getFormID()) {
        respawnRequired = true;
      }

      if (respawnRequired) {
        this.destroy();

        const player = Game.getPlayer() as Actor;
        // A replacement can spawn before the last setPosition resolves.
        // Only this spawn may apply the next step or mark the view ready.
        const generation = this.spawnGeneration;
        const stillSpawning = () => this.spawnGeneration === generation;

        const spawnMethodOriginal = {
          spawn(baseForm: Form, _spawnPosition: [number, number, number], _spawnRotation: [number, number, number]): ObjectReference {
            return player.placeAtMe(
              baseForm,
              1,
              true,
              true
            ) as ObjectReference;
          },

          triggerSpawnProcess(spawningRefr: ObjectReference, spawnPosition: [number, number, number], appearance: Appearance | null, callback: () => void) {
            new SpawnProcess(
              appearance,
              spawnPosition,
              spawningRefr.getFormID(),
              callback,
              stillSpawning
            );
          }
        };

        const spawnMethodStub = {
          spawn(baseForm: Form, spawnPosition: [number, number, number], spawnRotation: [number, number, number]): ObjectReference {
            const f = storage["formViewFunc1"] as Function;
            const ref: ObjectReference = f(baseForm, spawnPosition, spawnRotation);
            return ref;
          },

          triggerSpawnProcess(spawningRefr: ObjectReference, spawnPosition: [number, number, number], appearance: Appearance | null, callback: () => void) {
            const f = storage["formViewFunc2"] as Function;
            f(spawningRefr, spawnPosition, appearance, callback);
          }
        };

        const spawnUsingStubMethod = base.getType() === FormType.NPC
          && !this.appearanceState.appearance
          && storage["formViewFunc1Set"] === true
          && storage["formViewFunc2Set"] === true;
        const spawnMethod = spawnUsingStubMethod ? spawnMethodStub : spawnMethodOriginal;

        // THORNSWOOD PATCH (Thornswood #2483). A kept NPC is the reference a
        // plugin already placed: the server sends its id with 0x100000000
        // added, so refrId - 0x100000000 is that placed reference. Spawning a
        // second one left the plugin's copy standing at its authored spot until
        // the world cleaner picked it at random, so for a moment every kept
        // trader or animal stood twice. Take the placed one when it is there
        // and usable; spawn only when it is not (unloaded, already cleaned, or
        // a different base, e.g. leveled). It is switched off in its plugin
        // until it is taken (Thornswood #8886).
        const adopted = FormView.findKeptPlacedRef(model.refrId, base);
        if (adopted) {
          refr = adopted;
          this.adoption = { id: adopted.getFormID(), hasOffset: false };
        } else if (model.movement) {
          refr = spawnMethod.spawn(base, model.movement.pos, model.movement.rot);
        } else {
          printConsole("model.movement was " + model.movement);
        }

        this.state = {};
        delete this.wasHostedByOther;
        if (base.getType() !== FormType.NPC) {
          refr?.setAngle(
            model.movement?.rot[0] || 0,
            model.movement?.rot[1] || 0,
            model.movement?.rot[2] || 0
          );
          // THORNSWOOD PATCH (Thornswood #6718). A dropped item is placed by
          // the server, and placeAtMe here gives it no owner, so it takes its
          // cell's: in Belethor's shop your own clothes were Belethor's, and
          // picking them up was stealing. The game's own drop, which
          // dropItemService deletes, would have been yours. The server says
          // droppedByMe only to the one who dropped it, so only their game
          // owns it; everybody else's keeps it as the place has it.
          if (model.droppedByMe && refr) {
            const playerBase = ActorBase.from((Game.getPlayer() as Actor).getBaseObject());
            if (playerBase) {
              refr.setActorOwner(playerBase);
            }
          }
        } else {
          const race = Actor.from(refr)?.getRace()?.getFormID();
          const draugrRace = 0xd53;
          const falmerRace = 0x131f4;
          const chaurusRace = 0x131eb;
          const frostbiteSpiderRaceGiant = 0x4e507;
          const frostbiteSpiderRaceLarge = 0x53477;
          const dwarvenCenturionRace = 0x131f1;
          const dwarvenSphereRace = 0x131f2;
          const dwarvenSpiderRace = 0x131f3;
          const sprigganRace = 0x2013b77;
          const sprigganRace2 = 0xf3903;
          const sprigganRace3 = 0x13204;
          const sprigganRace4 = 0x401b644;
          const sprigganRace5 = 0x9aa44;
          const wolfRace = 0x1320a;

          // potential masterambushscript
          if (race === draugrRace
            || race === falmerRace
            || race === chaurusRace
            || race === frostbiteSpiderRaceGiant
            || race === frostbiteSpiderRaceLarge
            || race === dwarvenCenturionRace
            || race === dwarvenSphereRace
            || race === dwarvenSpiderRace
            || race === sprigganRace
            || race === sprigganRace2
            || race === sprigganRace3
            || race === sprigganRace4
            || race === sprigganRace5
            || race === wolfRace) {
            Actor.from(refr)?.setActorValue("Aggression", 2);
          }
        }

        if (refr !== null) {
          SpApiInteractor.getControllerInstance().lookupListener(WorldCleanerService).modWcProtection(refr.getFormID(), 1);
        }

        // TODO: reset all states?
        this.eqState = this.getDefaultEquipState();
        this.animState = this.getDefaultAnimState();

        this.ready = false;

        let spawnPos: [number, number, number];
        if (model.movement) {
          spawnPos = model.movement.pos;
          // printConsole("Spawn NPC at movement.pos");
        } else {
          spawnPos = ObjectReferenceEx.getPos(Game.getPlayer() as Actor);
          printConsole("Spawn NPC at player pos");
        }

        if (refr) {
          const onReady = () => {
            if (!stillSpawning()) return;
            this.ready = true;
            this.spawnMoment = Date.now();
          };
          const adoption = this.adoption;
          const appearance = model.appearance || null;
          if (adoption) {
            const cleaner = SpApiInteractor.getControllerInstance().lookupListener(WorldCleanerService);
            const current = () => this.adoption === adoption;
            cleaner.runPlaced(adoption.id, () => {
              if (current()) return new SpawnProcess(appearance, spawnPos, adoption.id, onReady, current,
                ref => !!model.serverNpcHealth && inDriverSeat(Actor.from(ref), model.movement)).done;
            });
          } else {
            spawnMethod.triggerSpawnProcess(refr, spawnPos, appearance, onReady);
          }
        } else {
          printConsole("Unable to triggerSpawnProcess for null refr");
        }

        if (model.appearance && model.appearance.name) {
          refr?.setDisplayName("" + model.appearance.name, true);
        }
        Actor.from(refr)?.setActorValue("attackDamageMult", 0);
      }
      this.refrId = (refr as ObjectReference).getFormID();
    }

    if (!this.ready) {
      return;
    }

    const refr = ObjectReference.from(Game.getFormEx(this.refrId));
    /*
      THORNSWOOD PATCH (Thornswood #7470). A placed reference is dealt with
      when it is loaded, once for each time it is loaded.

      dealWithRef is what blocks a door, so that a press goes to the server
      and the server moves the person. It ran only on the frame this view
      learned its id, and only if the reference was loaded in that frame.
      Views are made again after every loading screen (WorldView, "Reset all
      form views"), while the cell the person arrives in is still loading, so
      the doors there were never blocked. A press on one was then Skyrim's:
      it opened the door and loaded the room here, and activationService
      read the door as already opening and told the server nothing. The
      server still had the person outside, so the first move from inside was
      answered with a teleport back to where it had them (MovementValidation).
      Measured on main, 28 Nov 2026: every door that session pressed logged
      "blocked no", and the two load doors each logged "already opening or
      closing", a loading screen, then the server's teleport to the
      doorstep. A sack pressed in the same minute logged "blocked yes":
      every other placed reference is dealt with by remoteServer.ts, which
      waits for it to load (onceLoad); doors come here instead
      (skipFormViewCreation), and this did not wait.

      A reference that is not loaded has nothing to set the block on, so
      the flag goes down and it is dealt with again the next time it loads.
    */
    if (!refr) {
      this.dealtWith = false;
      this.takeDoorEvent();
      // A reloaded door can start with its plugin lock again even when
      // the server has no new lock packet for this same reference.
      this.kindOf = this.harvestedSetOn = this.openSetOn = this.lockSetOn = 0;
    } else if (refId && !this.dealtWith) {
      const base = refr.getBaseObject();
      if (!base) return;
      ObjectReferenceEx.dealWithRef(refr, base);
      this.dealtWith = true;
    }
    if (refr) {
      const actor = Actor.from(refr);
      // THORNSWOOD (Thornswood #9534). Death is a reliable property.
      // The last move can still say alive. Replaying that move after two
      // seconds asked for a respawn, and a delayed spawn could put deferred
      // kill and a million health back on a body. Leave corpse updates and
      // loot to the normal neighbour scripts.
      const deadNpc = !!actor && model.serverNpcHealth && model.isDead;
      if (actor && !this.localImmortal && !deadNpc) {
        actor.startDeferredKill();
        actor.setActorValue("health", 1000000);
        actor.setActorValue("magicka", 1000000);
        this.localImmortal = true;
      }
      const leftOver = deadNpc ? false : this.applyAll(refr, model);

      const gamemodeUpdateService = SpApiInteractor.getControllerInstance().lookupListener(GamemodeUpdateService);
      gamemodeUpdateService.updateNeighbor(refr, model, this.state);

      // THORNSWOOD (Thornswood #6254). Nothing left for a later frame unless
      // the form changes or a clock is due (wants()).
      this.settled = !leftOver && (!refId || this.dealtWith);
    }
  }

  destroy(): void {
    this.takeDoorEvent();
    ++this.spawnGeneration;
    this.isOnScreen = false;
    this.spawnMoment = 0;
    const refrId = this.refrId;
    // THORNSWOOD PATCH (Thornswood #1032). Only a reference this view spawned
    // (0xff...) has anything to delete, so only that asks for the next update.
    // update() calls destroy() on every frame for a form in another worldOrCell
    // (the view is already empty from the first frame on), and the old once()
    // here was subscribed and unsubscribed every one of those frames with a
    // callback that did nothing: 4,553 subscribes in six minutes of a dev
    // session at 12 frames a second, 28 September.
    if (refrId >= 0xff000000) {
      const cleaner = SpApiInteractor.getControllerInstance().lookupListener(WorldCleanerService);
      cleaner.retireView(refrId, () => {
        const refr = ObjectReference.from(Game.getFormEx(refrId));
        if (!refr) return;
        const ac = Actor.from(refr);
        if (ac) TESModPlatform.setWeaponDrawnMode(ac, -1);
        return refr.delete();
      });
    }

    const frozenId = this.frozenOn;
    if (frozenId) {
      this.frozenOn = 0;
      once("update", () => {
        if (this.frozenOn !== frozenId) {
          Actor.from(Game.getFormEx(frozenId))?.setActorValue("Paralysis", 0);
        }
      });
    }

    this.applyCastsQuietly(0);

    const unseenId = this.unseenOn;
    if (unseenId) {
      this.unseenOn = 0;
      once("update", () => {
        const ac = this.unseenOn !== unseenId && Actor.from(Game.getFormEx(unseenId));
        if (ac) {
          setShimmer(ac, false);
          ac.setAlpha(1, false);
        }
      });
    }

    // Thornswood #10617. Keep this view's protection through the last
    // native call. A replacement may already own the very same placed ID.
    const adoptedId = this.adoption?.id;
    const localHealRate = this.npcLocalHealRate;
    if (adoptedId) {
      this.adoption = undefined;
      const cleaner = SpApiInteractor.getControllerInstance().lookupListener(WorldCleanerService);
      cleaner.retireView(adoptedId, () => {
        const ac = Actor.from(Game.getFormEx(adoptedId));
        if (!ac) return;
        if (localHealRate !== undefined) ac.setActorValue("healRate", localHealRate);
        TESModPlatform.setWeaponDrawnMode(ac, -1);
        return ac.disable(false);
      });
    }

    this.localImmortal = false;
    this.appliedServerNpcHealth = undefined;
    this.npcLocalHealRate = undefined;
    this.nameTag?.remove();
  }

  // THORNSWOOD PATCH (Thornswood #2483). The placed reference a kept NPC
  // stands for, when it can be used as the view's reference.
  static findKeptPlacedRef(remoteRefrId: number | undefined, base: Form): Actor | null {
    if (!remoteRefrId || remoteRefrId < 0x100000000) {
      return null;
    }
    const placedId = remoteRefrId - 0x100000000;
    if (placedId <= 0 || placedId >= 0xff000000 || placedId === 0x14) {
      return null;
    }
    // THORNSWOOD PATCH (Thornswood #8886). A disabled placed reference is
    // taken too: Thornswood's last plugin switches every kept actor off, so
    // that this game never draws or runs the plugin's copy on its own (it
    // stood for a moment until the world cleaner deleted it, and walked its
    // own schedule into rooms). SpawnProcess moves the taken reference to the
    // server's position and then switches it on, as it does a spawned one.
    // A deleted one is gone and is never taken.
    const ac = Actor.from(Game.getFormEx(placedId));
    if (!ac || ac.getFormID() !== placedId || ac.isDeleted()) {
      return null;
    }
    const placedBase = ac.getBaseObject();
    if (!placedBase || placedBase.getFormID() !== base.getFormID()) {
      return null;
    }
    return ac;
  }

  private lastHarvestedApply = 0;
  private lastOpenApply = 0;
  private isSetNodeTextureSetApplied = false;
  private isSetNodeScaleApplied = false;

  // For a door or item either flag hides the same reference (#2328).
  private objectDisabled(model: FormModel): boolean {
    return !!(model.isHarvested || model.isDisabled || model.disabled);
  }

  // Whether something is left to do on a later frame (see wants()).
  private applyAll(refr: ObjectReference, model: FormModel): boolean {
    let forcedWeapDrawn: boolean | null = null;

    if (PlayerCharacterDataHolder.getCrosshairRefId() === this.refrId) {
      this.lastHarvestedApply = 0;
      this.lastOpenApply = 0;
    }
    const now = Date.now();
    // THORNSWOOD (Thornswood #6254). Only a door, a container, an activator
    // or furniture has an open state: SetOpen does nothing on an actor or an
    // item, and asking it of every NPC and dropped item every 133 ms made
    // their views due that often (wants()). Read once for each reference.
    this.isActorView = !!Actor.from(refr);
    if (this.kindOf !== this.refrId) {
      const base = this.isActorView ? null : refr.getBaseObject();
      const type = this.isActorView ? FormType.NPC : base?.getType();
      this.kindOf = type ? this.refrId : 0;
      this.baseType = type || 0;
      this.item = !!type && !this.isActorView && FormTypeEx.isItem(type);
      // A replacement item needs its own first move, including sequence 0.
      if (this.item) this.movState.everApplied = false;
      this.plainDoor = type === FormType.Door && this.refrId < 0xff000000 &&
        base?.getFormID() !== ModelApplyUtils.parentDoorBaseId;
      this.opens = type === FormType.Door || type === FormType.Container ||
        type === FormType.Activator || type === FormType.Furniture;
    }
    // Server changes take effect as soon as this reference is ready. The
    // clocks check the game's own changes and never delay a new value.
    const doorOrItem = this.item || this.baseType === FormType.Door;
    const hidden = doorOrItem ? this.objectDisabled(model) : !!model.isHarvested;
    const sameHarvest = this.harvestedSet === hidden && this.harvestedSetOn === this.refrId;
    if ((doorOrItem && !sameHarvest) || now - this.lastHarvestedApply > FormView.harvestedEveryMs) {
      this.lastHarvestedApply = now;
      if (doorOrItem) {
        // Disable and Enable are latent. A fast reversal can leave the old
        // disable queued, or the harvest callback can delete a re-enabled item.
        if (refr.isDisabled() !== hidden) {
          if (sameHarvest) this.noteDisabled(refr, hidden, !!model.isHarvested);
          if (hidden) refr.disableNoWait(false);
          else refr.enableNoWait(true);
        }
      } else {
        if (sameHarvest) this.noteHarvested(refr, hidden);
        ModelApplyUtils.applyModelIsHarvested(refr, hidden);
      }
      this.harvestedSet = hidden;
      this.harvestedSetOn = this.refrId;
    }
    const open = !!model.isOpen;
    const sameOpen = this.openSet === open && this.openSetOn === this.refrId;
    if (this.opens && (!sameOpen || now - this.lastOpenApply > FormView.openEveryMs)) {
      this.lastOpenApply = now;
      const event = this.takeDoorEvent();
      if (sameOpen) {
        this.noteOpen(refr, open, model, event, now);
      }
      ModelApplyUtils.applyModelIsOpen(refr, open);
      this.openSet = open;
      this.openSetOn = this.refrId;
    }
    // THORNSWOOD (Thornswood #9062). The lock as the server keeps it, when
    // this view takes a reference and each time the server says it.
    const lockNews = model.numLockChanges || 0;
    if (this.opens && (this.lockSetOn !== this.refrId || this.lockSeen !== lockNews)) {
      this.lockSetOn = this.refrId;
      this.lockSeen = lockNews;
      ModelApplyUtils.applyModelIsLocked(refr, model.refrId || 0, model.isLocked);
      ModelApplyUtils.applyModelLockLatch(refr, model.refrId || 0, model.lockLatch);
      ModelApplyUtils.applyModelLockLevel(refr, model.lockLevel);
    }
    this.applyCastsQuietly(model.castsQuietly === true ? this.refrId : 0);
    this.applyCriticalStage(refr, model.criticalStage || 0);
    // A person's own game stops them, and their copy here does as they do.
    this.applyFrozen(refr, model.isFrozen === true && !model.appearance);
    this.applyInvisible(refr, model.isInvisible === true);
    if (!this.isSetNodeScaleApplied) {
      this.isSetNodeScaleApplied = true;
      ModelApplyUtils.applyModelNodeScale(refr, model.setNodeScale);
    }
    if (!this.isSetNodeTextureSetApplied) {
      this.isSetNodeTextureSetApplied = true;
      ModelApplyUtils.applyModelNodeTextureSet(refr, model.setNodeTextureSet);
    }

    if (
      model.inventory &&
      PlayerCharacterDataHolder.getCrosshairRefId() == this.refrId &&
      !isBadMenuShown()
    ) {
      // Do not let actors breaking their equipment via inventory apply
      // However, actually, actors do not have inventory in their models
      // Except your clone.
      if (!Actor.from(refr)) {
        ModelApplyUtils.applyModelInventory(refr, model.inventory);
        model.inventory = undefined;
      }
    }

    if (model.animation) {
      if (model.animation.animEventName === "SkympFakeUnequip") {
        forcedWeapDrawn = false;
      } else if (model.animation.animEventName === "SkympFakeEquip") {
        forcedWeapDrawn = true;
      }
    }

    const alreadyHosted = this.isHostedHere();
    this.wasHostedHere = alreadyHosted;
    // THORNSWOOD (Thornswood #10234). The horse this character rides is moved
    // by this game, like an NPC it hosts.
    const riddenHere = !!model.thornswoodRider && model.thornswoodRider ===
      SpApiInteractor.getControllerInstance().lookupListener(RemoteServer).getMyRemoteRefrId();
    const movedHere = alreadyHosted || riddenHere;
    setDefaultAnimsDisabled(this.refrId, movedHere ? false : true);

    if (movedHere) {
      Actor.from(refr)?.clearKeepOffsetFromActor();
    }

    // THORNSWOOD (Thornswood #6247). Each time the server says who hosts
    // this, this game may ask once more (tryHostIfNeed).
    const hostNews = model.numHostedByOtherChanges || 0;
    if (hostNews !== this.movState.hostNews) {
      this.movState.hostNews = hostNews;
      this.movState.askedToHost = false;
    }

    if (model.placedTransform) {
      const target = model.placedTransform;
      if (this.lastPlacedTransform !== target || this.lastPlacedRefId !== this.refrId) {
        const location = Game.getFormEx(target.worldOrCell);
        // Papyrus angles are degrees; MoveTo_Impl takes native radians.
        const [rx, ry, rz] = target.rot.map((degrees) => degrees * (Math.PI / 180));
        TESModPlatform.moveRefrToPosition(refr, Cell.from(location), WorldSpace.from(location),
          ...target.pos, rx, ry, rz);
        this.lastPlacedTransform = target;
        this.lastPlacedRefId = this.refrId;
      }
    } else if (model.movement) {
      let ac = Actor.from(refr);
      // THORNSWOOD (Thornswood #6247). This asked to host an actor whenever
      // 1.5 s passed without a move for it, which made every game send every
      // still actor's place every 130 ms only to stay out of this. Moves now
      // come only on change, and the server says when nobody hosts an NPC
      // (isHostedByOther false), which is when the branch below asks.

      if (
        (this.item && !this.movState.everApplied) ||
        +(model.numMovementChanges as number) !==
        this.movState.lastNumChanges ||
        Date.now() - this.movState.lastApply > FormView.moveEveryMs
      ) {
        // THORNSWOOD (Thornswood #8486). The 2 s clock, with no move from the
        // server since the last one put on: how far the game took it.
        const byClock = +(model.numMovementChanges as number) === this.movState.lastNumChanges;
        this.movState.lastApply = Date.now();
        if (model.isHostedByOther || !this.movState.everApplied) {
          const backup = model.movement.isWeapDrawn;
          if (forcedWeapDrawn === true || forcedWeapDrawn === false) {
            model.movement.isWeapDrawn = forcedWeapDrawn;
          }
          try {
            // A rider attached to a horse already has an engine transform.
            const attached = !!model.thornswoodMount && !!SpApiInteractor.getControllerInstance()
              .lookupListener(RemoteServer).currentMountForView(refr.getFormID());
            if (!attached && !riddenHere) {
              const movedFrom = applyMovement(refr, model.movement, !!model.isMyClone,
                !model.serverNpcHealth, !!model.serverNpcHealth, this.adoption);
              if (byClock && this.movState.everApplied && movedFrom) {
                this.noteMoved(refr, movedFrom, model.movement.pos);
              }
            }
          } catch (e) {
            if (e instanceof RespawnNeededError) {
              this.lastWorldOrCell = model.movement.worldOrCell;
              this.destroy();
              this.refrId = 0;
              this.appearanceBasedBaseId = 0;
              return true;
            } else {
              throw e;
            }
          }
          model.movement.isWeapDrawn = backup;

          this.movState.lastNumChanges = +(model.numMovementChanges as number);
          this.movState.everApplied = true;
        } else {
          const remoteId = this.remoteRefrId;
          if (ac && remoteId && ac.is3DLoaded()) {
            ac.clearKeepOffsetFromActor();

            if (!alreadyHosted && this.tryHostIfNeed(ac, remoteId)) {
              TESModPlatform.setWeaponDrawnMode(ac, -1);
            }
          }
        }
      }
    }

    this.isServerNpc = !!model.serverNpcHealth;
    const loaded3D = refr.is3DLoaded();
    if (!model.serverNpcHealth && this.npcLocalHealRate !== undefined) {
      const actor = Actor.from(refr);
      if (actor) {
        actor.setActorValue("healRate", this.npcLocalHealRate);
        this.npcLocalHealRate = undefined;
        this.appliedServerNpcHealth = undefined;
      }
    }
    if (model.serverNpcHealth && typeof model.healthPercentage === "number" &&
        model.healthPercentage !== this.appliedServerNpcHealth) {
      const actor = Actor.from(refr);
      if (actor && !actor.isDead()) {
        if (this.npcLocalHealRate === undefined) {
          // Skyrim's local regeneration would change only this copy.
          this.npcLocalHealRate = actor.getBaseActorValue("healRate");
          actor.setActorValue("healRate", 0);
        }
        setActorValuePercentage(actor, "health", model.healthPercentage);
        this.appliedServerNpcHealth = model.healthPercentage;
      }
    }
    if (loaded3D) {
      // Thornswood #9525. An idle can follow waking before the next frame,
      // or while this actor has no 3D. Apply the bed change once, first.
      if (model.pendingBed) {
        if (model.pendingBed.numChanges !== model.animation?.numChanges) {
          // A faster ordinary packet may already have played. Don't
          // replace that view's last serial and make it play twice.
          applyAnimation(refr, model.pendingBed, { ...this.animState });
        }
        model.pendingBed = undefined;
      }
      if (model.animation) {
        this.aimShot(model.animation);
        applyAnimation(refr, model.animation, this.animState);
      }
      // Use them only once, for spawning actors with correct animations
      this.animState.useAnimOverrides = false;
    }


    if (model.equipment) {
      if (this.eqState.lastNumChanges !== model.equipment.numChanges) {
        const ac = Actor.from(refr);
        // If we do not block inventory here, we will be able to reproduce the bug:
        // 1. Place ~90 bots and force them to reequip iron swords to the left hand (rate should be ~50ms)
        // 2. Open your inventory and reequip different items fast
        // 3. After 1-2 minutes close your inventory and see that HUD disappeared
        if (
          ac &&
          !isBadMenuShown() &&
          Date.now() - this.eqState.lastEqMoment > 500 &&
          Date.now() - this.spawnMoment > -1 &&
          this.spawnMoment > 0
        ) {
          //if (this.spawnMoment > 0 && Date.now() - this.spawnMoment > 5000) {
          if ((this.isServerNpc && applyHands(ac, this.eqState.applied, model.equipment)) ||
              applyEquipment(ac, model.equipment)) {
            this.eqState.lastNumChanges = model.equipment.numChanges;
            this.eqState.applied = model.equipment;
          }
          this.eqState.lastEqMoment = Date.now();
          //}
          //const res: boolean = applyEquipment(ac, model.equipment);
          //if (res) this.eqState.lastNumChanges = model.equipment.numChanges;
        }
      }
    }

    this.drawOverHead(refr, model);

    return ((!!model.animation || !!model.pendingBed) && !loaded3D)
      || (!!model.equipment && this.isActorView && this.eqState.lastNumChanges !== model.equipment.numChanges)
      || (!!model.movement && !model.placedTransform && !this.movState.everApplied);
  }

  /*
    THORNSWOOD (Thornswood #6254). What follows the camera rather than the
    server: a person's face is tinted again when it comes on screen, and
    their name over the head moves with them on the screen. FormViewArray
    runs this alone, every frame, for a view with nothing else to do
    (drawEachFrame), and applyAll runs it as part of a whole update.
  */
  drawEachFrame(model: FormModel): void {
    if ((!model.appearance && !model.isInvisible) || !this.refrId) {
      return;
    }
    const refr = ObjectReference.from(Game.getFormEx(this.refrId));
    if (!refr) {
      // Gone: a whole update on the next frame finds out why.
      this.settled = false;
      return;
    }
    // How far off they are changes with every step of either.
    this.applyInvisible(refr, model.isInvisible === true);
    this.drawOverHead(refr, model);
  }

  private drawOverHead(refr: ObjectReference, model: FormModel): void {
    // Thornswood #6254. The face and its label share one reading of this
    // person's head in this frame. The label still projects 32 units higher.
    let headPos: NiPoint3 | undefined;
    if (model.appearance) {
      const actor = Actor.from(refr);
      if (actor && !PlayerCharacterDataHolder.isInJumpState()) {
        if (PlayerCharacterDataHolder.getWorldOrCell()) {
          if (
            this.lastPcWorldOrCell &&
            PlayerCharacterDataHolder.getWorldOrCell() !== this.lastPcWorldOrCell
          ) {
            // Redraw tints if PC world/cell changed
            this.isOnScreen = false;
          }
          this.lastPcWorldOrCell = PlayerCharacterDataHolder.getWorldOrCell();
        }

        headPos = NameTag.headPosition(actor);
        const [screenPoint] = worldPointToScreenPoint(headPos);
        const isOnScreen =
          screenPoint[0] > 0 &&
          screenPoint[1] > 0 &&
          screenPoint[2] > 0 &&
          screenPoint[0] < 1 &&
          screenPoint[1] < 1 &&
          screenPoint[2] < 1;
        if (isOnScreen != this.isOnScreen) {
          this.isOnScreen = isOnScreen;
          if (isOnScreen) {
            actor.queueNiNodeUpdate();
            (Game.getPlayer() as Actor).queueNiNodeUpdate();
          }
        }
      }
    }

    if (FormView.isDisplayingNicknames && this.refrId && model.appearance?.name) {
      const playerActor = Game.getPlayer()!;
      const distance = playerActor.getDistance(refr);
      const isVisibleByPlayer = !model.movement?.isSneaking
        && !model.isInvisible
        && distance <= NameTag.maxDrawDistance
        && playerActor.hasLOS(refr)
        && !NameTag.isHiddenByOutfit(refr);
      if (isVisibleByPlayer) {
        if (!this.nameTag) {
          const emitter = SpApiInteractor.getControllerInstance().emitter;
          this.nameTag = new NameTag(
            (textId) => emitter.emit("nicknameCreate", { remoteRefrId: this.getRemoteRefrId(), textId }),
            (textId) => emitter.emit("nicknameDestroy", { remoteRefrId: this.getRemoteRefrId(), textId })
          );
        }
        this.nameTag.draw(refr, distance, () => refr.getDisplayName(), headPos);
      } else {
        this.nameTag?.remove();
      }
    } else {
      this.nameTag?.remove();
    }
  }

  // THORNSWOOD (Thornswood #8486). The three notes, each only when the game's
  // state is not what this view last set.
  // Every correction counts in storage; the note itself is left once a view,
  // reference and kind, so one fight the game keeps up does not crowd out the
  // others in the kept list.
  private note(what: string, refr: ObjectReference, had: unknown, server: unknown, extra?: Record<string, unknown>): void {
    const key = what + ":" + this.refrId;
    const sample = extra?.doorEvent ? key + ":event" : key;
    if (this.noted.has(sample)) {
      try {
        countViewCorrection();
      } catch (e) {
        // A note is a measurement; it never stops the view.
      }
      return;
    }
    this.noted.add(key);
    if (sample !== key) this.noted.add(sample);
    noteViewCorrection(what, refr, this.remoteRefrId || 0, had, server, extra);
  }

  private noteDisabled(refr: ObjectReference, disabled: boolean, harvested: boolean): void {
    this.note("enabled", refr, disabled ? "enabled" : "disabled",
      disabled ? (harvested ? "disabled (harvested)" : "disabled") : "enabled",
      { kind: this.isActorView ? "actor" : String(this.baseType) });
  }

  private noteHarvested(refr: ObjectReference, harvested: boolean): void {
    try {
      const type = this.baseType;
      if (type === FormType.Tree || type === FormType.Flora) {
        if (refr.isHarvested() !== harvested) {
          this.note("harvested", refr, !harvested, harvested);
        }
      } else if (refr.isDisabled() !== harvested) {
        this.noteDisabled(refr, harvested, harvested);
      }
    } catch (e) {
      // A note is a measurement; it never stops the view.
    }
  }

  // TEMPORARY Thornswood #8486: keep only the cause category for this visit.
  private doorEvents?: Map<number, DoorEvent>;

  observeDoor(model: FormModel | undefined, opened: boolean, cause: ObjectReference | undefined,
    events: Map<number, DoorEvent>): void {
    if (!model || this.baseType !== FormType.Door || this.refrId !== model.refrId ||
        this.openSetOn !== this.refrId || this.openSet !== !!model.isOpen || opened === this.openSet ||
        (model.numChanges || 0) !== this.seenChanges) return;
    const origin = !cause ? "none" : cause.getFormID() === 0x14 ? "self" : Actor.from(cause) ? "actor" : "reference";
    events.set(this.refrId, { view: this, model, changes: this.seenChanges, at: Date.now(), opened, cause: origin });
    this.doorEvents = events;
  }

  private takeDoorEvent(): DoorEvent | undefined {
    const events = this.doorEvents;
    this.doorEvents = undefined;
    const event = events?.get(this.refrId);
    if (!events || event?.view !== this) return;
    events.delete(this.refrId);
    return event;
  }

  private noteOpen(refr: ObjectReference, open: boolean, model: FormModel, event: DoorEvent | undefined, now: number): void {
    try {
      if (this.baseType !== FormType.Door) {
        return;
      }
      // 1 open, 2 opening, 3 closed, 4 closing (ObjectReference.GetOpenState).
      const state = refr.getOpenState();
      const wrong = open ? state === 3 || state === 4 : state === 1 || state === 2;
      if (wrong) {
        const ageMs = event ? now - event.at : -1;
        // Only the next check may use the event. Discard stalled frames
        // and backwards wall time, even if no other check ran.
        const doorEvent = event && event.model === model && event.changes === this.seenChanges &&
          event.opened !== open && ageMs >= 0 && ageMs <= 2 * FormView.openEveryMs
          ? { action: event.opened ? "open" : "close", cause: event.cause, ageMs } : undefined;
        this.note("open", refr, state, open, doorEvent ? { doorEvent } : undefined);
      }
    } catch (e) {
      // A note is a measurement; it never stops the view.
    }
  }

  // END TEMPORARY Thornswood #8486

  private noteMoved(refr: ObjectReference, had: NiPoint3, server: NiPoint3): void {
    try {
      const dist = Math.hypot(had[0] - server[0], had[1] - server[1], had[2] - server[2]);
      // Under 8 units is the float and the ground settling, not a move.
      if (dist >= 8) {
        this.note("moved", refr, had.map(Math.round), server.map(Math.round),
          { dist: Math.round(dist) });
      }
    } catch (e) {
      // A note is a measurement; it never stops the view.
    }
  }

  // Thornswood #6254. This view already pairs the game's reference with the
  // server's ID. In test-6254-form-view-visits.js, 220 forms at 30 fps with
  // none hosted made 5,880 reverse lookups in a second. Those searches read
  // 565,140 local IDs. WorldView searches only regular views, never clones.
  private isHostedHere(): boolean {
    const hosted = storage['hosted'];
    if (!Array.isArray(hosted) || !hosted.length || !this.refrId) {
      return false;
    }
    // Placed references, including adopted NPCs, use their own ID here.
    // A spawned copy of a placed NPC can have the extra 2^32 on the wire.
    const id = this.refrId < 0xff000000 ? this.refrId : this.isCloneView ? 0 : this.remoteRefrId;
    if (!id) return false;
    const shortId = id >= 0x100000000 ? id - 0x100000000 : id;
    return hosted.includes(shortId) || hosted.includes(shortId + 0x100000000);
  }

  private getAppearanceBasedBase(): number {
    const base = ActorBase.from(Game.getFormEx(this.appearanceBasedBaseId));
    if (!base && this.appearanceState.appearance) {
      this.appearanceBasedBaseId = applyAppearance(this.appearanceState.appearance).getFormID();
    }
    return this.appearanceBasedBaseId;
  }

  private getLeveledBase(templateChain: number[] | undefined): number {
    if (templateChain === undefined) {
      return 0;
    }

    const str = templateChain.join(',');

    if (this.leveledBaseId === 0) {
      // @ts-ignore
      const leveledBase = TESModPlatform.evaluateLeveledNpc(str);
      if (!leveledBase) {
        printConsole("Failed to evaluate leveled npc", str);
      }
      this.leveledBaseId = leveledBase?.getFormID() || 0;
    }

    return this.leveledBaseId;
  }

  private getDefaultEquipState() {
    return { lastNumChanges: 0, lastEqMoment: 0, applied: undefined as (undefined | Equipment) };
  };

  private getDefaultAppearanceState() {
    return { lastNumChanges: 0, appearance: null as (null | Appearance) };
  };

  private getDefaultAnimState() {
    return { lastNumChanges: 0, useAnimOverrides: true };
  };

  // THORNSWOOD (Thornswood #6247). Asks once each time the server says the
  // actor is free (FormModel.numHostedByOtherChanges), reliably: an NPC whose
  // hoster is still there and can see it is not taken from it, and the server
  // tells an asker that came too late who has it. Until then it asked again
  // every second for as long as nobody it knew of hosted the actor.
  private tryHostIfNeed(ac: Actor, remoteId: number) {
    if (this.movState.askedToHost) {
      return false;
    }
    const last = lastTryHost[remoteId];
    if (!last || Date.now() - last >= 1000) {
      lastTryHost[remoteId] = Date.now();

      if (
        getMovement(ac).worldOrCell ===
        getMovement(Game.getPlayer() as Actor).worldOrCell
      ) {
        this.movState.askedToHost = true;
        tryHost(remoteId);
        return true;
      }
    }
    return false;
  };

  // THORNSWOOD (Thornswood #8993). Whether this is another person's
  // character, drawn here with their appearance, and not an NPC.
  isPersonCopy(): boolean {
    return !!this.appearanceState.appearance;
  }

  // THORNSWOOD (Thornswood #10192). Whether this is an NPC the server runs.
  isServerNpcCopy(): boolean {
    return this.isServerNpc;
  }

  getLocalRefrId(): number {
    return this.refrId;
  }

  // THORNSWOOD (Thornswood #10192). The event that lets a server NPC's arrow
  // go names whom it is shot at, and the game aims this copy's arrow there
  // (ShotAim.h in skyrim-platform). Said before the event is played, and only
  // for an event not played yet.
  private aimShot(animation: Animation): void {
    const aimedAt = animation.aimedAt;
    if (aimedAt === undefined || this.animState.lastNumChanges === animation.numChanges) {
      return;
    }
    const mine = SpApiInteractor.getControllerInstance().lookupListener(RemoteServer).getMyRemoteRefrId();
    setShotTarget(this.refrId, serverIdToLocalId(aimedAt, mine));
  }

  getRemoteRefrId(): number {
    return this.remoteRefrId as number;
  }

  private refrId = 0;
  private adoption?: { id: number; hasOffset: boolean };
  private spawnGeneration = 0;
  private ready = false;
  // Whether the loaded placed reference has been through dealWithRef (#7470).
  private dealtWith = false;
  private animState = this.getDefaultAnimState();
  private lastPlacedTransform?: FormModel['placedTransform'];
  private lastPlacedRefId?: number;
  private movState = {
    lastNumChanges: 0,
    lastApply: 0,
    everApplied: false,
    hostNews: 0,
    askedToHost: false,
  };
  private appearanceState = this.getDefaultAppearanceState();
  private eqState = this.getDefaultEquipState();
  private appearanceBasedBaseId = 0;
  private leveledBaseId = 0;
  private isOnScreen = false;
  private lastPcWorldOrCell = 0;
  private lastWorldOrCell = 0;
  private spawnMoment = 0;
  private wasHostedByOther: boolean | undefined = undefined;
  private state = {};
  private localImmortal = false;
  private appliedServerNpcHealth?: number;

  // THORNSWOOD (Thornswood #9919). A body that comes apart (Destroy Living
  // leaves ash) does so in every game near, and is gone in one that comes
  // near later: at the last stage of either kind only the pile is left. It
  // is whole again when the server says so.
  private applyCriticalStage(refr: ObjectReference, stage: number): void {
    const shown = this.criticalStageOn === this.refrId ? this.criticalStage : 0;
    if (shown === stage) {
      return;
    }
    const actor = Actor.from(refr);
    if (!actor) {
      return;
    }
    this.criticalStageOn = this.refrId;
    this.criticalStage = stage;
    actor.setCriticalStage(stage);
    if (stage === 2 || stage === 4) {
      actor.setAlpha(0, false);
    } else if (stage === 0) {
      actor.setAlpha(1, false);
    }
  }
  // THORNSWOOD (Thornswood #10534). The server says when a spell freezes an
  // NPC and when it is free. The effect itself does nothing in this game
  // (ParalysisLeftToServer in skyrim-platform).
  private applyFrozen(refr: ObjectReference, frozen: boolean): void {
    if (frozen === (this.frozenOn === this.refrId)) {
      return;
    }
    const actor = Actor.from(refr);
    if (!actor) {
      return;
    }
    this.frozenOn = frozen ? this.refrId : 0;
    actor.setActorValue("Paralysis", frozen ? 1 : 0);
  }
  private frozenOn = 0;

  // THORNSWOOD (Thornswood #10550). Somebody the server says is invisible is
  // a shimmer within three metres and nothing further off. A body drawn anew
  // is drawn whole, so what is applied counts only while it stands drawn.
  private applyInvisible(refr: ObjectReference, invisible: boolean): void {
    if (!invisible && !this.unseenOn) {
      return;
    }
    const actor = Actor.from(refr);
    if (!actor) {
      return;
    }
    if (!invisible) {
      this.unseenOn = 0;
      this.unseenGone = undefined;
      setShimmer(actor, false);
      actor.setAlpha(1, false);
      return;
    }
    if (!actor.is3DLoaded()) {
      this.unseenGone = undefined;
      return;
    }
    if (this.unseenOn !== this.refrId || this.unseenGone === undefined) {
      this.unseenOn = this.refrId;
      this.unseenGone = undefined;
      setShimmer(actor, true);
    }
    const me = Game.getPlayer();
    const gone = !me || me.getDistance(actor) > kShimmerWithin;
    if (gone !== this.unseenGone) {
      actor.setAlpha(gone ? 0 : 1, this.unseenGone !== undefined);
      this.unseenGone = gone;
    }
  }
  private unseenOn = 0;

  // THORNSWOOD (Thornswood #9823). The reference whose spells make no sound,
  // 0 for none. The game gives a gone reference's id to the next one, so an
  // id this view lets go is taken off.
  private applyCastsQuietly(refrId: number): void {
    if (refrId === this.quietOn) {
      return;
    }
    if (this.quietOn) {
      setCastsQuietly(this.quietOn, false);
    }
    this.quietOn = refrId;
    if (refrId) {
      setCastsQuietly(refrId, true);
    }
  }
  private quietOn = 0;
  private unseenGone: boolean | undefined = undefined;
  private criticalStage = 0;
  private criticalStageOn = 0;
  private npcLocalHealRate?: number;
  private isServerNpc = false;
  // Made the first time their name is drawn: most forms never have one.
  private nameTag: NameTag | undefined = undefined;
  // THORNSWOOD (Thornswood #6254). See wants().
  private settled = false;
  private seenChanges = -1;
  private isActorView = false;
  private item = false;
  private plainDoor = false;
  private opens = false;
  private kindOf = 0;
  private baseType = 0;
  // THORNSWOOD (Thornswood #8486). What this view last set, and on which
  // reference, for noteViewCorrection.
  private harvestedSet: boolean | undefined = undefined;
  private harvestedSetOn = 0;
  private openSet: boolean | undefined = undefined;
  private openSetOn = 0;
  // THORNSWOOD (Thornswood #9062). The reference and FormModel.numLockChanges
  // the lock was last set for.
  private lockSetOn = 0;
  private lockSeen = -1;
  private noted = new Set<string>();
  private wasHostedHere = false;
  private static readonly openEveryMs = 133;
  private static readonly harvestedEveryMs = 666;
  private static readonly moveEveryMs = 2000;


  public static isDisplayingNicknames: boolean = true;
}
