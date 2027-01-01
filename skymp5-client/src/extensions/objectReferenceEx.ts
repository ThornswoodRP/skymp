import { Cell, Flora, Form, FormType, MotionType, ObjectReference, TreeObject } from "skyrimPlatform";
import * as sp from "skyrimPlatform";
import { NiPoint3 } from "../sync/movement";
import { FormTypeEx } from "./formTypeEx";
import { ServerLocks } from "../view/serverLocks";
import { hasPaidUnlock } from "../features/paidUnlocks";

export class ObjectReferenceEx {
  static getWorldOrCell(self: ObjectReference): number {
    let world = self.getWorldSpace();
    if (world) {
      return world.getFormID();
    }

    let cell = self.getParentCell();
    if (cell) {
      return cell.getFormID();
    }

    return 0;
  }

  static getPos(self: ObjectReference): NiPoint3 {
    return [self.getPositionX(), self.getPositionY(), self.getPositionZ()];
  };

  static getDistance(a: NiPoint3, b: NiPoint3) {
    const deltaX = a[0] - b[0];
    const deltaY = a[1] - b[1];
    const deltaZ = a[2] - b[2];
    return Math.sqrt(deltaX * deltaX + deltaY * deltaY + deltaZ * deltaZ);
  };

  static getDistanceNoZ(a: NiPoint3, b: NiPoint3) {
    const deltaX = a[0] - b[0];
    const deltaY = a[1] - b[1];
    return Math.sqrt(deltaX * deltaX + deltaY * deltaY);
  };

  /*
    THORNSWOOD PATCH (Thornswood #4598). THE BASES THE SERVER ANSWERS FIRST.

    dealWithRef below chooses by record type, and the gamemode answers some
    bases that no type rule names: a chopping block is furniture that is no
    bench, an ore vein is an activator. Left unblocked, the presser's own
    Skyrim sat them at the block or started the swing before the server had
    said whether they may, and the gamemode could only end it afterwards.

    So the server names those bases (the customPacket "serverFirstBases",
    activationService), and every reference of one of them is blocked the way
    a bench is: a refused press changes nothing on this machine, and an
    allowed one comes back as the server's activation.

    The list can arrive after references have streamed, and a later list can
    drop a base, so each furniture and activator reference dealt with is
    remembered and dealt with again when a list arrives. Nothing else is
    remembered: no other type is decided by the list.
  */
  private static serverFirstBases = new Set<number>();
  private static serverFirstReferences = new Set<number>();
  private static listedRefs = new Set<number>();

  static resetServerFirstActivation(): void {
    ObjectReferenceEx.setServerFirstBases([]);
  }

  /*
    THORNSWOOD (Thornswood #10233). THE GAME IS ASKED IN AN UPDATE, NEVER HERE.

    The lists change here at once and touch nothing in the game, because every
    caller runs in the tick: the server's packet, a lost connection and a new
    one. No game function can be called there (CallNativeApi throws "can't be
    called in this context"), and the references were looked up here all the
    same, so a lost connection stopped on that throw before a new one was
    asked for: the game stood in an empty world until it was closed. The
    references already standing are dealt with in the next update, where the
    game answers.
  */
  static setServerFirstBases(baseIds: number[], referenceIds: number[] = []): void {
    ObjectReferenceEx.serverFirstBases = new Set(baseIds);
    ObjectReferenceEx.serverFirstReferences = new Set(referenceIds);
    // The front must skip its extra native activation for the same controls.
    if (sp.storage) {
      sp.storage.thornswoodServerFirstReferences = ObjectReferenceEx.serverFirstReferences;
    }
    if (ObjectReferenceEx.dealAgainAsked) {
      return;
    }
    ObjectReferenceEx.dealAgainAsked = true;
    sp.once("update", () => {
      ObjectReferenceEx.dealAgainAsked = false;
      ObjectReferenceEx.dealWithListedRefs();
    });
  }

  private static dealAgainAsked = false;

  /*
    A reference that outlives its connection stays remembered: coming back
    into a world that is still loaded loads no cell again, so nothing else
    would block it for the new connection's list. One that is gone, or whose
    id something else has now, is forgotten.
  */
  private static dealWithListedRefs(): void {
    ObjectReferenceEx.listedRefs.forEach((refrId) => {
      const refr = sp.ObjectReference.from(sp.Game.getFormEx(refrId));
      const base = refr ? refr.getBaseObject() : null;
      const type = base ? base.getType() : undefined;
      if (!refr || !base || (type !== FormType.Furniture && type !== FormType.Activator)) {
        ObjectReferenceEx.listedRefs.delete(refrId);
        return;
      }
      ObjectReferenceEx.dealWithRef(refr, base);
    });
  }

  /*
    THORNSWOOD PATCH (Thornswood #6253). THE PLACED REFERENCES THE SERVER
    HOLDS, DEALT WITH AS THEIR CELL LOADS.

    The server holds every plugin reference of these base types that is not
    initially disabled (WorldState::AttachEspmRecord): furniture, activators,
    containers, items, and flora and trees that give an ingredient. Upstream
    it sent a CreateActor for each one that came near, changed or not, and
    the message was what called dealWithRef here: 316 of them at Whiterun's
    gate, up to 655 in Solitude. The server now sends only the ones that
    differ from the plugins (MpObjectReference::IsAsThePluginsPlaceIt), so the
    rest are dealt with here instead, from this machine's own plugins, which
    are the server's (the load order check): the same references, the same
    rules, without a message each.

    Doors also wait for the server before they open. Prepare them on cell
    load even when the server's FormView for one is still being built. A
    disabled reference is left out as the server leaves out an initially
    disabled one; one the server holds disabled is sent anyway. A reference
    the server changed still arrives as a CreateActor and is dealt with again.
  */
  private static readonly placedTypes = [
    FormType.Furniture, FormType.Activator, FormType.Container, FormType.Door,
    FormType.Flora, FormType.Tree,
    FormType.Ammo, FormType.Armor, FormType.Book, FormType.Ingredient,
    FormType.Light, FormType.Potion, FormType.ScrollItem, FormType.SoulGem,
    FormType.Weapon, FormType.Misc, FormType.Key,
  ];

  static dealWithPlacedRefs(cell: Cell): void {
    for (const type of ObjectReferenceEx.placedTypes) {
      const n = cell.getNumRefs(type);
      for (let i = 0; i < n; i++) {
        const refr = cell.getNthRef(i, type);
        if (!refr || refr.getFormID() >= 0xff000000 || refr.isDisabled()) {
          continue;
        }
        const base = refr.getBaseObject();
        if (!base) {
          continue;
        }
        if (type === FormType.Flora && !Flora.from(base)?.getIngredient()) {
          continue;
        }
        if (type === FormType.Tree && !TreeObject.from(base)?.getIngredient()) {
          continue;
        }
        // THORNSWOOD (Thornswood #9062). See ServerLocks.notePlaced.
        if (type === FormType.Door || type === FormType.Container) {
          ServerLocks.notePlaced(refr);
        }
        ObjectReferenceEx.dealWithRef(refr, base);
      }
    }
  }

  // Thornswood #11279. The cell can arrive before the owner's skills. A
  // purchase or a change of character can also happen in an existing cell.
  // Only revisit shut doors and chests, and only on a change in permission.
  private static lockedRefs = new Set<number>();
  private static couldPick: boolean | undefined;

  static refreshPickPermission(): void {
    const allowed = hasPaidUnlock("locks") === true;
    if (allowed === ObjectReferenceEx.couldPick) return;
    ObjectReferenceEx.couldPick = allowed;
    ObjectReferenceEx.lockedRefs.forEach(id => {
      const ref = sp.ObjectReference.from(sp.Game.getFormEx(id));
      const base = ref?.getBaseObject();
      if (!ref || !base || !ref.isLocked() || ref.isDisabled() ||
          (base.getType() !== FormType.Door && base.getType() !== FormType.Container)) {
        ObjectReferenceEx.lockedRefs.delete(id);
        return;
      }
      ObjectReferenceEx.dealWithRef(ref, base);
    });
  }

  // The caller has checked that the reference is locked and not latched.
  // A Requires Key lock keeps Skyrim's key handling and prompt.
  static needsPickSkill(self: ObjectReference, type: FormType): boolean {
    return (type === FormType.Door || type === FormType.Container) &&
      !hasPaidUnlock("locks") && self.getLockLevel() < 255;
  }

  static dealWithRef(self: ObjectReference, base: Form): void {
    const t = base.getType();
    const isItem = FormTypeEx.isItem(t);

    // BlackFallsBarrow02, door isn't opening via SetOpen so we're hacking it.
    // Not blocking activation & asking parent to activate until will be in the correct state
    // See also modelApplyUtils.ts
    const caveGSecretDoor01 = 0x6f703;

    /*
      A trained character uses Skyrim's lockpicking game. For somebody
      without Pick locks, block it before the press. ActivationService
      sends that press to the server to check for a key instead (#11279).

      Activators are not blocked either: levers, chains, bars and shrines
      are Skyrim's to run and the server has no scripts for them. Furniture,
      containers, doors, items and actors go through the server.

      THORNSWOOD PATCH (Thornswood #3080). A plant or a tree goes through the
      server too, before Skyrim picks it.

      Upstream left Flora and Tree unblocked ("I don't think it's
      necessary"). Unblocked, the presser's own Skyrim played the pick,
      emptied the plant and put the produce in its own pack with the game's
      "added" line before the server had said anything. When the server said
      no, the gamemode had to take the produce back out and tell this client
      to un-pick the plant (putBack, on a four second timer). Blocked, a press
      only sends the activation: a refused one changes nothing on this
      machine, and the server hands over what an allowed one gives.

      THORNSWOOD PATCH (Thornswood #6621). All furniture waits for the server.
      Crafting benches already did (#3080), but an ordinary seat processed
      the physical press locally and then processed the server's FURN answer
      again. ActivationService announces both kinds; the server owns their
      occupancy and returns one allowed default activation. Blocking the
      initial local press gives seats that same single path. A refused press
      changes nothing, and ordinary beds, chairs and crafting benches each
      process an accepted press once.

      THORNSWOOD PATCH (Thornswood #4598). And any base the server names as
      one it answers first (setServerFirstBases): a chopping block, an ore
      vein. A locked reference still comes first, as above.

      THORNSWOOD (Thornswood #9062). Except a latched half of a load door
      (ServerLocks): it opens from its side while locked, through the
      server, so it stays blocked and Skyrim's lockpicking stays away.
    */
    const listed = t === FormType.Furniture || t === FormType.Activator;
    const referenceId = self.getFormID();
    if (listed) {
      ObjectReferenceEx.listedRefs.add(referenceId);
    }
    const locked = self.isLocked();
    if (locked && (t === FormType.Door || t === FormType.Container)) {
      ObjectReferenceEx.lockedRefs.add(referenceId);
      // A cell can arrive between two updates, while the new character is
      // loading. Recheck that reference even if both characters can pick.
      if ((hasPaidUnlock("locks") === true) !== ObjectReferenceEx.couldPick) {
        ObjectReferenceEx.couldPick = undefined;
      }
    } else {
      ObjectReferenceEx.lockedRefs.delete(referenceId);
    }
    if (locked && !ServerLocks.latched(referenceId)) {
      self.blockActivation(ObjectReferenceEx.needsPickSkill(self, t));
    } else if (t === FormType.Container
      || isItem
      || t === FormType.NPC
      || t === FormType.Flora
      || t === FormType.Tree
      || t === FormType.Furniture
      || (listed && (ObjectReferenceEx.serverFirstBases.has(base.getFormID()) ||
        ObjectReferenceEx.serverFirstReferences.has(referenceId)))
      || (t === FormType.Door && self.getBaseObject()?.getFormID() !== caveGSecretDoor01)) {
      self.blockActivation(true);
    } else {
      self.blockActivation(false);
    }

    if (isItem) {
      self.setMotionType(MotionType.Keyframed, false);
    }

    // https://github.com/skyrim-multiplayer/issue-tracker/issues/36
    if (t === FormType.Flora && Flora.from(base)?.getIngredient()) {
      self.setMotionType(MotionType.Keyframed, false);
    }
  }
}
