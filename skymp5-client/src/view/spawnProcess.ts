import { ObjectReference, Game, Actor, MotionType } from "skyrimPlatform";
import { Appearance, applyTints } from "../sync/appearance";
import { NiPoint3 } from "../sync/movement";
import { ObjectReferenceEx } from "../extensions/objectReferenceEx";
import { traceSpawnEnd, traceSpawnStage, traceSpawnStart } from "./spawnTrace";

export class SpawnProcess {
  /*
    THORNSWOOD. WHERE THE SPAWN POSITION IS KEPT, AND WHY IT IS PUT BACK.

    Patrick, 21 September, playing it: "To many fucking NPCs spawning man all at
    once group together, on top of players", and again: "why is 5 chcikens
    psawing on top of me or 3 wolfs or a whole ass giant on top of me dude".

    formView spawns every neighbour with player.placeAtMe(base, 1, true, true).
    placeAtMe always places at the caller, so every NPC in the province is born
    standing on the person, disabled, and this class is what is supposed to move
    it away before anybody sees it. The move is the first line of the
    constructor and it is correct.

    WHAT UNDOES IT IS THE LAST LINE. resurrect() on an actor resets it, and a
    reset returns an actor to its editor location. For a reference made by
    placeAtMe there is no editor location in any plugin: the engine's idea of
    where it belongs is where it was placed, which is the person. So the
    sequence was move, enable, and then snap straight back onto whoever was
    standing there, which is exactly what the clips show. It is not a race and
    it is not the server sending a bad position: the server's position was
    applied and then discarded.

    So the position is remembered and re-applied after the actor is resurrected
    and after a non-actor has its motion type set, which are the two last things
    that happen to a spawning reference. Re-applying a position that is already
    right costs one engine call and is harmless; not re-applying it put a giant
    on Patrick's head.

    It is deliberately a re-apply rather than a reordering. Enabling before
    positioning would show the NPC at the person for a frame, and resurrecting
    before enabling is not something this engine promises anything about.

    THORNSWOOD (Thornswood #1287). Each step below writes one line to
    thornswood-spawn.log once it has resolved (start, moved, enabled,
    resurrected or keyframed, settled), or "gone <step>" where the reference
    went away, so a capture can show where the actor stood between enable and
    the put-back. The lines only read; see spawnTrace.ts.
  */
  private spawnPos: NiPoint3;

  /*
    THORNSWOOD PATCH (Thornswood #4584). A CHARACTER WITH AN APPEARANCE
    CANNOT BE TALKED TO.

    Looking at another person drew Skyrim's own "Talk <name>" over
    Thornswood's look panel, the adventure menu and the name tags, and in
    third person Better Third Person Selection drew a second copy of the
    same line at the person. A person's character is a clone of a vanilla
    NPC with that person's race, and every playable race carries "Allow PC
    Dialogue", so the game offered a conversation nobody can have: the
    client blocks the activation (movementApply.ts), and the line stayed.

    Measured, not guessed. The front's look line (thornswood-front.js,
    gamePromptSaid) read the HUD's own rollover on Main on 24 Nov 2026:
    "TalkPatrickTestie", activation blocked yes. SkyrimSE.exe 1.6.1170
    says where that text comes from: TESNPC's GetActivateText (Address
    Library id 24716) writes the "sTalk" setting only when the actor's
    CanTalkToPlayer (id 37469) is true, and CanTalkToPlayer reads the
    reference's ExtraCanTalkToPlayer first and the race's Allow PC Dialogue
    flag only when there is none. AllowPCDialogue(false) writes that extra
    data, so the game has no text to draw. Nothing else asks it: the HUD's
    crosshair data (id 40621) looks the picked reference up before it asks
    for any text, and that lookup is where SKSE's crosshair hook sits
    (skse64_1_6_1170.dll patches the call at 0x744eb8), so
    Game.getCurrentCrosshairRef still answers the person and Thornswood's
    own panel still finds them. Only the Talk line hangs on it: every other
    line GetActivateText can write is chosen before CanTalkToPlayer is
    asked. NPCs have no appearance and keep their prompts.

    It is written after resurrect, the last thing that resets the actor,
    and once: the extra data lives on the reference until it goes, and a
    new reference (a respawn, a new appearance) comes back through here.
  */
  private isPerson: boolean;

  readonly done?: Promise<void>;

  constructor(
    appearance: Appearance | null,
    pos: NiPoint3,
    refrId: number,
    private callback: () => void,
    private current?: () => boolean,
  ) {
    this.spawnPos = pos;
    this.isPerson = !!appearance;

    const refr = ObjectReference.from(Game.getFormEx(refrId));
    if (!refr || refr.getFormID() !== refrId) {
      traceSpawnEnd("gone-start", refrId);
      return;
    }

    traceSpawnStart(refrId, pos);
    this.done = refr.setPosition(...pos).then(() => this.enable(appearance, refrId));
  }

  // A departing view cannot cancel a native call already in progress.
  // Stop before the next one, including before telling the view it is ready.
  private released(refrId: number): boolean {
    if (!this.current || this.current()) return false;
    traceSpawnEnd("released", refrId);
    return true;
  }

  private enable(appearance: Appearance | null, refrId: number) {
    if (this.released(refrId)) return;
    const refr = ObjectReference.from(Game.getFormEx(refrId));
    if (!refr || refr.getFormID() !== refrId) {
      traceSpawnEnd("gone-moved", refrId);
      return;
    }
    traceSpawnStage("moved", refrId);

    const ac = Actor.from(refr);
    if (ac && appearance) {
      applyTints(ac, appearance);
    }
    return refr.enable(false).then(() => this.resurrect(refrId));
  }

  private resurrect(refrId: number) {
    if (this.released(refrId)) return;
    const refr = ObjectReference.from(Game.getFormEx(refrId));
    if (!refr || refr.getFormID() !== refrId) {
      traceSpawnEnd("gone-enabled", refrId);
      return;
    }
    traceSpawnStage("enabled", refrId);

    const ac = Actor.from(refr);
    if (ac) {
      return ac.resurrect().then(() => this.settle(refrId, "resurrected"));
    }

    ObjectReferenceEx.dealWithRef(refr, refr.getBaseObject()!);

    return refr
      .setMotionType(MotionType.Keyframed, true)
      .then(() => this.settle(refrId, "keyframed"));
  }

  /*
    THORNSWOOD. The last word on where it stands. See the note at the top.
  */
  private settle(refrId: number, step: string) {
    if (this.released(refrId)) return;
    const refr = ObjectReference.from(Game.getFormEx(refrId));
    if (!refr || refr.getFormID() !== refrId) {
      // Gone between calls. There is nothing to place and nothing to call back
      // about, and this is a normal outcome for somebody who walked out of
      // range while the spawn was still running.
      traceSpawnEnd("gone-" + step, refrId);
      return;
    }
    traceSpawnStage(step, refrId);

    if (this.isPerson) {
      Actor.from(refr)?.allowPCDialogue(false);
    }

    return refr.setPosition(...this.spawnPos).then(() => {
      if (this.released(refrId)) return;
      traceSpawnEnd("settled", refrId);
      this.callback();
    });
  }
}
