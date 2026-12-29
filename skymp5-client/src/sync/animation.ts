/* eslint-disable @typescript-eslint/no-empty-function */
import {
  ObjectReference,
  Debug,
  hooks,
  hooksStorage,
  Actor,
  Utility,
  Game,
  storage,
  // @ts-expect-error (TODO: Remove in 2.10.0)
  setCollision
} from "skyrimPlatform";
import { Movement } from "./movement";
import { applyWeapDrawn } from "./movementApply";
import { getViewFromStorage } from "../view/worldViewMisc";

export enum AnimationEventName {
  Ragdoll = "Ragdoll",
  GetUpBegin = "GetUpBegin",
};

export interface Animation {
  animEventName: string;
  numChanges: number;
  // Thornswood #10192. Whom a server NPC's shot is aimed at, by the server's
  // form id, on the event that lets the arrow go.
  aimedAt?: number;
}

// Thornswood #9525. These change a lasting pose. Both lying down and
// standing up report Standing in movement updates, so a later move cannot
// replace the graph event. Keep this list paired with OnUpdateAnimation.
export const isBedTransition = (name: string): boolean =>
  name === "IdleBedLeftEnterStart" || name === "IdleBedRightEnterStart" || name === "IdleBedExitStart";

export interface AnimationApplyState {
  lastNumChanges: number;
  useAnimOverrides: boolean;
}

/*
  THORNSWOOD PATCH (Thornswood #9057). The hook that decides which events the
  game may play (setupHooks) is a hook script: it runs on the game thread that
  sends the event, so the game no longer stops for this thread. It cannot see
  this file's variables, so what it needs is kept in hooksStorage, under these
  keys:
    skymp.idleAllowed.<refrId>:<name>     idles from the network still to play
    skymp.defaultAnimsDisabled.<refrId>   actors whose own attacks are blanked
    skymp.attackAllowed.<refrId>:<name>   an attack from the network to play
    skymp.staggersFromNetwork.<refrId>    staggers from the network to play
  The hook script takes them with hooksStorage.take, which this thread's
  adds cannot interleave with.
*/
const idleAllowedKey = (refrId: number, name: string) => "skymp.idleAllowed." + refrId + ":" + name;
const defaultAnimsDisabledKey = (refrId: number) => "skymp.defaultAnimsDisabled." + refrId;
const attackAllowedKey = (refrId: number, name: string) => "skymp.attackAllowed." + refrId + ":" + name;
export const staggersFromNetworkKey = (refrId: number) => "skymp.staggersFromNetwork." + refrId;

const addToCount = (key: string) => {
  hooksStorage.add(key, 1);
};

/*
  THORNSWOOD PATCH (Thornswood #489). A stagger that came over the network is
  played; a stagger this game raises on somebody else's actor still is not.

  deathService.ts blanks "staggerStart" for every actor from 0xff000000 up,
  upstream's #962: when you power attack someone, your own game staggers them
  on your screen and theirs does not, so upstream turned the guess off. But
  the person who was staggered does stagger in their own game (a hit, a
  shield bash, a shout, the server's Break and Wreck), on their own
  character, 0x14, which that hook leaves alone. AnimationSource sends that
  event like any other, applyAnimation below plays it on their actor here
  with Debug.sendAnimationEvent, and the same hook blanked it on arrival, so
  nobody else ever saw it.

  So applyAnimation counts each stagger it plays for an actor, and the hook
  in deathService.ts lets one through for each, taking one off the count
  under staggersFromNetworkKey. Everything else it blanks as before.

  The count is taken by the hook, never cleared after the call: Skyrim
  Platform does not send the event inside Debug.sendAnimationEvent, it queues
  it for the game thread (CallNative.cpp, isSendAnimEvent, gameThrQ.AddTask)
  and the hook runs when the game sends it, after this returns. The attacks
  allowed under skymp.attackAllowed work the same way, for the same reason.
*/
export const StaggerEventName = "staggerStart";

const actorSitAnimsLowerCase = [
  'idlestoolenterplayer',
  'idlestoolenter',
  'idlestoolenterinstant',
  'idlechairrightenter',
  'idlechairleftenter',
  'idlechairfrontenter',
  'idlechairenterinstant',
  'idlejarlchairenter',
  'idlejarlchairenterinstant',
  'idlesnowelfprincechairdialogue',
  'idlesnowelfprincechairenter',
  'idlesnowelfprincechairenterinstant',
  'idlechairchildenterinstant',
  'idlechairchildfrontenter',
  'idlechairchildleftenter',
  'idlechairchildrightenter',
];

const actorGetUpAnimsLowerCase = [
  'idlestoolbackexit',
  'idlechairrightexit',
  'idlechairrightquickexit',
  'idlechairleftexit',
  'idlechairleftquickexit',
  'idlechairfrontexit',
  'idlechairfrontquickexit',
  'idlechairchildfrontexit',
  'idlechairchildleftexit',
  'idlechairchildrightexit'
];

// It's critical for values to be the correct case, not just lowercase, otherwise 'allowedIdles' check will break
// We don't want to modify the check itself, because it'll be slower
const animOverridesLowerCase: Record<string, string | undefined> = {
  'idlechairbook_onepage': 'IdleChairEnterInstant',
  'idlechairshoulderflex': 'IdleChairEnterInstant',
  'idlechairwrite': 'IdleChairEnterInstant',
  'idlechairarmscrossedvar1': 'IdleChairEnterInstant',
  'chaireatingstart_vampiremeat': 'IdleChairEnterInstant',
  'chairreadingstart': 'IdleChairEnterInstant',
  'chairvampireeatingstart': 'IdleChairEnterInstant',
  'chairdrinkingstart': 'IdleChairEnterInstant',
  'chaireatingstart': 'IdleChairEnterInstant',

  // The only triple animation we know for now. One base anim to sit, then two to eat
  'chaireatingsoupstart': 'IdleChairEnterInstant',
  'idleeatsoup': 'IdleChairEnterInstant',

  // No need to re-play the animation, use instant variant for spawning actors
  // This is not essential, but makes the sync feel more smooth. The list is not complete.
  'idlechairrightenter': 'IdleChairEnterInstant',
  'idlechairleftenter': 'IdleChairEnterInstant',
  'idlechairfrontenter': 'IdleChairEnterInstant',

  // Untested yet looks correct
  'idlesnowelfprincefireandforget': 'IdleSnowElfPrinceChairEnterInstant',
  'idletablemugenter': 'IdleTableEnterInstant',
  'idletabledrinkenter': 'IdleTableEnterInstant',
  'idletabledrinkandmugenter': 'IdleTableEnterInstant'
};

// Thornswood #9498. These poses last only until the person walks away.
// A chair activity can be stored as its original event or as the instant
// seat used on first draw. Table seats do not change collision.
export const endsOnFootstep = (name: string): boolean => {
  const key = name.toLowerCase();
  const replacement = animOverridesLowerCase[key];
  const pose = typeof replacement === 'string' ? replacement.toLowerCase() : key;
  return pose === 'motiondrivenidle' || pose === 'idledialogueexpressivestart' ||
    pose === 'idletableenterinstant' || actorSitAnimsLowerCase.includes(pose);
};

// unclassified:

// IdleChairEnterInstant
// IdleChairEnterStart
// IdleChairEnterStop
// IdleChairEnterToSit
// IdleChairExitStart
// IdleChairExitToStand
// IdleChairSitting
// IdleLeftChairEnterStart
// ChairIdle
// IdleRightChairEnterStart
// IdleLeftChairEnterStart

const isIdle = (animEventName: string) => {
  const animEventNameLowerCase = animEventName.toLowerCase();
  return (
    animEventNameLowerCase === "motiondrivenidle" ||
    (animEventNameLowerCase.startsWith("idle") &&
      animEventNameLowerCase !== "idlestop" &&
      animEventNameLowerCase !== "idleforcedefaultstate")
  );
};

export const applyAnimation = (
  refr: ObjectReference,
  anim: Animation,
  state: AnimationApplyState
): void => {
  if (state.lastNumChanges === anim.numChanges) {
    return;
  }
  state.lastNumChanges = anim.numChanges;

  if (state.useAnimOverrides) {
    const animOverride = animOverridesLowerCase[anim.animEventName.toLowerCase()];
    if (animOverride !== undefined) {
      anim.animEventName = animOverride;
    }
  }

  const animEventNameLowerCase = anim.animEventName.toLowerCase();

  if (isIdle(anim.animEventName)) {
    addToCount(idleAllowedKey(refr.getFormID(), anim.animEventName));
  }

  const ac = Actor.from(refr);

  if (anim.animEventName === "SkympFakeEquip") {
    if (ac) {
      applyWeapDrawn(ac, true);
    }
    return;
  }

  if (anim.animEventName === "SkympFakeUnequip") {
    if (ac) {
      applyWeapDrawn(ac, false);
    }
    return;
  }

  if (anim.animEventName === "Ragdoll") {
    if (ac) {
      if (storage["animationFunc1Set"] === true) {
        // @ts-ignore
        storage["animationFunc1"](ac);
      } else {
        ac.pushActorAway(ac, 0);
        ac.setActorValue("Variable10", -1000);
      }
    }
    return;
  }

  if (hooksStorage.get(defaultAnimsDisabledKey(refr.getFormID())) === true) {
    if (animEventNameLowerCase.includes("attack")) {
      hooksStorage.set(attackAllowedKey(refr.getFormID(), anim.animEventName), true);
    }
  }

  // THORNSWOOD PATCH (Thornswood #489): see staggersFromNetwork above.
  if (anim.animEventName === StaggerEventName) {
    addToCount(staggersFromNetworkKey(refr.getFormID()));
  }

  Debug.sendAnimationEvent(refr, anim.animEventName);

  if (anim.animEventName === "GetUpBegin") {
    const refrId = refr.getFormID();
    Utility.wait(1).then(() => {
      const ac = Actor.from(Game.getFormEx(refrId));
      if (ac) {
        ac.setActorValue("Variable10", 1000);
      }
    });
  }

  if (actorSitAnimsLowerCase.find((x) => x === animEventNameLowerCase) !== undefined) {
    setCollision(refr.getFormID(), false);
  }

  if (actorGetUpAnimsLowerCase.find((x) => x === animEventNameLowerCase) !== undefined) {
    setCollision(refr.getFormID(), true);
  }
};

export const setDefaultAnimsDisabled = (
  refrId: number,
  disabled: boolean
): void => {
  hooksStorage.set(defaultAnimsDisabledKey(refrId), disabled ? true : undefined);
};

export class AnimationSource {
  constructor(refr: ObjectReference) {
    this.refrId = refr.getFormID();
    hooks.sendAnimationEvent.add({
      enter: () => { },
      leave: (ctx) => {
        if (ctx.selfId !== this.refrId) {
          return;
        }

        if (!ctx.animationSucceeded) {
          // Workaround, see carryAnimSystem.ts in gamemode
          // Case-sensetive check here for better performance
          if (ctx.animEventName !== "OffsetCarryBasketStart") {
            return;
          }
        }
        this.onSendAnimationEvent(ctx.animEventName);
      },
    });
  }

  filterMovement(mov: Movement): Movement {
    if (this.weapDrawnBlocker >= Date.now()) {
      mov.isWeapDrawn = true;
    }
    if (this.weapNonDrawnBlocker >= Date.now()) {
      mov.isWeapDrawn = false;
    }

    if (this.sneakBlocker === mov.isSneaking) {
      this.sneakBlocker = null;
    } else if (this.sneakBlocker === true) {
      mov.isSneaking = true;
    } else if (this.sneakBlocker === false) {
      mov.isSneaking = false;
    }

    return mov;
  }

  getAnimation(): Animation {
    const { numChanges, animEventName } = this;
    return { numChanges, animEventName };
  }

  // The last transition survives a newer idle in the same input sample.
  // Its existing numChanges tells the sender whether it has already gone.
  bedTransition?: Animation;

  private onSendAnimationEvent(animEventName: string) {
    if (ignoredAnims.has(animEventName)) {
      return;
    }

    const lower = animEventName.toLowerCase();

    const isTorchEvent = lower.includes("torch");
    if (animEventName.toLowerCase().includes("unequip") && !isTorchEvent) {
      this.weapNonDrawnBlocker = Date.now() + 300;
      animEventName = "SkympFakeUnequip";
    } else if (animEventName.toLowerCase().includes("equip") && !isTorchEvent) {
      this.weapDrawnBlocker = Date.now() + 300;
      animEventName = "SkympFakeEquip";
    }

    if (animEventName === "SneakStart") {
      this.sneakBlocker = true;
      return;
    }
    if (animEventName === "SneakStop") {
      this.sneakBlocker = false;
      return;
    }

    this.numChanges++;
    this.animEventName = animEventName;
    if (this.refrId === 0x14 && isBedTransition(animEventName)) {
      this.bedTransition = this.getAnimation();
    }
  }

  private refrId = 0;
  private numChanges = 0;
  private animEventName = "";

  private weapNonDrawnBlocker = 0;
  private weapDrawnBlocker = 0;
  private sneakBlocker: boolean | null = null;
}

const ignoredAnims = new Set<string>([
  "moveStart",
  "moveStop",
  "turnStop",
  "CyclicCrossBlend",
  "CyclicFreeze",
  "TurnLeft",
  "TurnRight",
]);

// The keys above, as the hook script below reads them; isIdle as above.
const gameThreadAnimsScript = `
function isIdle(name) {
  const lower = name.toLowerCase();
  return lower === "motiondrivenidle" ||
    (lower.startsWith("idle") && lower !== "idlestop" && lower !== "idleforcedefaultstate");
}
function enter(ctx) {
  const id = ctx.selfId;
  const name = ctx.animEventName;
  if (hooksStorage.get("skymp.defaultAnimsDisabled." + id) === true) {
    if (name.toLowerCase().includes("attack")) {
      if (!hooksStorage.take("skymp.attackAllowed." + id + ":" + name)) {
        ctx.animEventName = "";
        return;
      }
    }
  }

  // ShowRaceMenu forces this anim
  if (name === "OffsetBoundStandingPlayerInstant") {
    ctx.animEventName = "";
    return;
  }

  // Disable idle animations for 0xff actors
  if (id < 0xff000000) {
    return;
  }
  if (isIdle(name) && !hooksStorage.take("skymp.idleAllowed." + id + ":" + name)) {
    ctx.animEventName = "";
  }
}
`;

let animationHooksInstalled = false;

export const setupHooks = (): void => {
  // Thornswood #9525. Another auth attempt can call setup again. A second
  // script would blank the very event the first just let through.
  if (animationHooksInstalled) {
    return;
  }
  hooks.sendAnimationEvent.add(gameThreadAnimsScript);

  // Thornswood #9514. Live beds use the furniture graph, without Skyrim's
  // sleep menu. Finish the wake on the actor whose graph accepted it, not
  // when the network packet arrives or the game-thread call is queued.
  hooks.sendAnimationEvent.add({
    enter: () => { },
    leave: ({ selfId, animationSucceeded }) => {
      if (!animationSucceeded) {
        return;
      }
      if (selfId !== 0x14 && (selfId < 0xff000000 || !getViewFromStorage()?.isPersonCopy(selfId))) {
        return;
      }
      const actor = selfId === 0x14 ? Game.getPlayer() : Actor.from(Game.getFormEx(selfId));
      if (!actor || !actor.is3DLoaded() || actor.isDead()) {
        return;
      }
      // Hook notifications run later. Do not touch a new sit or sleep.
      // GetSleepState: 4 is waking, 0 is awake.
      const sleep = actor.getSleepState();
      if ((sleep !== 0 && sleep !== 4) || actor.getSitState() !== 0) {
        return;
      }
      // SKSE Actor.psc: BlinkLeft and BlinkRight. ResetExpressionOverrides
      // would clear all facial expressions, phonemes and modifiers.
      actor.setExpressionModifier(0, 0);
      actor.setExpressionModifier(1, 0);
    },
  }, undefined, undefined, "IdleBedExitStart");
  animationHooksInstalled = true;
};
