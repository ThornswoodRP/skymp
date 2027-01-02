import {
  ObjectReference,
  Actor,
  Game,
  TESModPlatform,
  Debug
} from "skyrimPlatform";
import { RespawnNeededError } from "../lib/errors";
import { Movement, RunMode, AnimationVariables, Transform, NiPoint3 } from "./movement";
import { ObjectReferenceEx } from "../extensions/objectReferenceEx";
import { SpApiInteractor } from "../services/spApiInteractor";

const sqr = (x: number) => x * x;

// Heading wraps at north. Both movement paths need the shortest turn.
const headingDifference = (target: number, current: number): number => {
  const difference = (target - current) % 360;
  if (difference > 180) return difference - 360;
  if (difference < -180) return difference + 360;
  return difference;
};

// Thornswood #8934. CartDriverOnCart targets the driver's unkeyed link.
// The keyed link goes to a passenger seat. Compare reference IDs, since
// the furniture read and the linked reference can be different wrappers.
export const inDriverSeat = (ac: Actor | null, m: Movement | undefined): boolean => {
  if (!ac || !m || m.runMode !== "Standing" || m.speed !== 0 || m.isInJumpState || m.isDead ||
      ac.getFormID() >= 0xff000000 || ac.getSitState() !== 3 || ac.isDead() || ac.isDisabled() ||
      ac.getCurrentPackage()?.getFormID() !== 0x72a09 || ObjectReferenceEx.getWorldOrCell(ac) !== m.worldOrCell) {
    return false;
  }
  const seat = ac.getLinkedRef(null);
  return !!seat && seat.getBaseObject()?.getFormID() === 0x103442 && // CartFurnitureDriver
    ac.getFurnitureReference()?.getFormID() === seat.getFormID();
};

// serverRouted: the server walks this NPC along its navmesh (its
// serverNpcHealth property), so every place it sends is on that route.
// #8486. Return the starting position of a requested position change.
// A seated driver can still receive the rest of this update without one.
export const applyMovement = (refr: ObjectReference, m: Movement, isMyClone?: boolean, applyHealth = true,
  serverRouted = false, adoption?: { hasOffset: boolean }): NiPoint3 | undefined => {
  if (teleportIfNeed(refr, m)) {
    return;
  }

  // Z axis isn't useful here
  const acX = refr.getPositionX();
  const acY = refr.getPositionY();
  const lagUnitsNoZ = Math.round(Math.sqrt(sqr(m.pos[0] - acX) + sqr(m.pos[1] - acY)));

  if (isMyClone === true) {
    SpApiInteractor.getControllerInstance().emitter.emit("newLocalLagValueCalculated", { lagUnitsNoZ });
  }

  const ac = Actor.from(refr);
  // The server keeps a coach at its marker. Once the package has seated
  // the driver, even a zero-distance translateTo would move the actor
  // separately from that furniture. Still process the rest of the update.
  const seated = serverRouted && inDriverSeat(ac, m);
  const movedFrom = seated ? undefined : translateTo(refr, m, serverRouted);
  if (!ac) {
    return movedFrom;
  }

  let lookAt = null;
  if (m.lookAt) {
    try {
      lookAt = Game.findClosestActor(
        m.lookAt[0],
        m.lookAt[1],
        m.lookAt[2],
        128
      );
    } catch (e) {
      lookAt = null;
    }
  }

  if (lookAt) {
    ac.setHeadTracking(true);
    ac.setLookAt(lookAt, false);
  } else {
    ac.setHeadTracking(false);
  }

  // THORNSWOOD (Thornswood #8574): no stopCombat here. A person's character
  // never starts Skyrim's combat at all (PersonCombat in skyrim-platform).
  ac.blockActivation(true);

  if (!seated) {
    keepOffsetFromActor(ac, m);
    if (adoption) adoption.hasOffset = true;
  } else if (adoption?.hasOffset) {
    // Release only the self-follow we installed while he was standing.
    ac.clearKeepOffsetFromActor();
    adoption.hasOffset = false;
  }

  applySprinting(ac, m.runMode === "Sprinting");
  applyBlocking(ac, m);
  applySneaking(ac, m.isSneaking);
  applyWeapDrawn(ac, m.isWeapDrawn);
  if (applyHealth) {
    applyHealthPercentage(ac, m.healthPercentage);
  }

  SpApiInteractor.getControllerInstance().emitter.emit("applyDeathStateEvent", { actor: ac, isDead: m.isDead });
  return movedFrom;
};

const keepOffsetFromActor = (ac: Actor, m: Movement) => {
  let offsetAngle = headingDifference(m.rot[2], ac.getAngleZ());
  if (Math.abs(offsetAngle) < 5) {
    offsetAngle = 0;
  }

  if (m.runMode === "Standing") {
    // THORNSWOOD (Thornswood #9495). An archer can change aim without
    // taking a step. TranslateTo only runs for a move or a large turn.
    // Keep the pitch relative to the copy here, just like its heading.
    const pitch = m.isWeapDrawn && !m.isDead
      ? headingDifference(m.rot[0], ac.getAngleX()) : 0;
    return ac.keepOffsetFromActor(ac, 0, 0, 0, pitch, 0, offsetAngle, 1, 1);
  }
  const offset = [
    3 * Math.sin((m.direction / 180) * Math.PI),
    3 * Math.cos((m.direction / 180) * Math.PI),
    getOffsetZ(m.runMode),
  ];

  ac.keepOffsetFromActor(
    ac,
    offset[0],
    offset[1],
    offset[2],
    0,
    0,
    offsetAngle,
    m.runMode === "Walking" ? 2048 : 1,
    1,
  );
};

const getOffsetZ = (runMode: RunMode) => {
  switch (runMode) {
    case "Walking":
      return -512;
    case "Running":
      return -1024;
  }
  return 0;
};

const applySprinting = (ac: Actor, isSprinting: boolean) => {
  if (ac.isSprinting() != isSprinting) {
    Debug.sendAnimationEvent(ac, isSprinting ? "SprintStart" : "SprintStop");
  }
};

const applyBlocking = (ac: Actor, m: AnimationVariables) => {
  if (ac.getAnimationVariableBool("IsBlocking") != m.isBlocking) {
    Debug.sendAnimationEvent(ac, m.isBlocking ? "BlockStart" : "BlockStop");
    Debug.sendAnimationEvent(ac, m.isSneaking ? "SneakStart" : "SneakStop");
  }
};

const applySneaking = (ac: Actor, isSneaking: boolean) => {
  const currentIsSneaking =
    ac.isSneaking() || ac.getAnimationVariableBool("IsSneaking");
  if (currentIsSneaking != isSneaking) {
    Debug.sendAnimationEvent(ac, isSneaking ? "SneakStart" : "SneakStop");
  }
};

export const applyWeapDrawn = (ac: Actor, isWeapDrawn: boolean): void => {
  if (ac.isWeaponDrawn() !== isWeapDrawn) {
    TESModPlatform.setWeaponDrawnMode(ac, isWeapDrawn ? 1 : 0);
  }
};

const applyHealthPercentage = (ac: Actor, healthPercentage: number) => {
  const currentPercentage = ac.getActorValuePercentage('health');
  if (currentPercentage === healthPercentage) {
    return;
  }

  const currentMax = ac.getBaseActorValue('health');
  const deltaPercentage = healthPercentage - currentPercentage;
  const k = 0.25;
  if (deltaPercentage > 0) {
    ac.restoreActorValue('health', deltaPercentage * currentMax * k);
  } else if (deltaPercentage < 0) {
    ac.damageActorValue('health', deltaPercentage * currentMax * k);
  }
};

// Use global temp var to avoid allocation of an array on each translateTo
const gTempTargetPos: NiPoint3 = [0, 0, 0];

// THORNSWOOD PATCH (Thornswood #8645). A server NPC is put where the server
// put it, never ahead of it. The lead below (speed * 0.2 s along the heading)
// guesses where an actor that another game moves has got to since its last
// place was sent. The server walks its NPCs from a navmesh triangle's center
// to the middle of the edge it shares with the next one, then on to that
// triangle's center, and each step stops at the end of its leg, so the place
// it sends is always on that route. The lead carried the NPC on past the end
// of each leg, and translateTo neither collides nor falls, so a running NPC
// (370 units a second, NPC_Default_MT) was drawn up to 74 units beyond each
// turn of its route: through the cave wall beside the turn. Measured on
// Skyrim.esm's navmeshes of Haemar's Cavern and Haemar's Shame: of the 6,760
// route legs, 2,065 put the drawn NPC off walkable ground, 572 of them more
// than 32 units past its edge and up to 69; with no lead, none. So a server
// NPC gets no lead, and it moves at its own pace, catching up within the same
// 0.2 s when it is further behind.
const translateTo = (refr: ObjectReference, m: Movement, serverRouted = false) => {
  let time = 0.2;
  if (m.isInJumpState || m.runMode !== "Standing") {
    time = 0.2;
  }

  // Local lag compensation
  // TODO: Remove "|| 0" hack (added to support old MpClientPlugin)
  const distanceAdd = serverRouted ? 0 : (m.speed || 0) * time;
  const direction = m.rot[2] + m.direction;
  gTempTargetPos[0] = m.pos[0];
  gTempTargetPos[1] = m.pos[1];
  gTempTargetPos[2] = m.pos[2];

  // We do not want to add pos in case of standing-jumping
  if (m.runMode !== "Standing") {
    gTempTargetPos[0] += Math.sin(direction / 180 * Math.PI) * distanceAdd;
    gTempTargetPos[1] += Math.cos(direction / 180 * Math.PI) * distanceAdd;
  }

  const refrRealPos = ObjectReferenceEx.getPos(refr);
  const distance = ObjectReferenceEx.getDistance(refrRealPos, gTempTargetPos);

  const speed = serverRouted ? Math.max(m.speed || 0, distance / time) : distance / time;

  const angleDiff = Math.abs(headingDifference(m.rot[2], refr.getAngleZ()));
  if (
    m.runMode !== "Standing" ||
    m.isInJumpState ||
    ObjectReferenceEx.getDistanceNoZ(refrRealPos, gTempTargetPos) > 8 ||
    angleDiff > 80 ||
    Actor.from(refr)?.getSitState() === 3
  ) {
    const actor = Actor.from(refr);
    if (actor && actor.getActorValue("Variable10") < -999) {
      return;
    }

    if (!actor || !actor.isDead()) {
      refr.translateTo(
        gTempTargetPos[0],
        gTempTargetPos[1],
        gTempTargetPos[2],
        m.rot[0],
        m.rot[1],
        m.rot[2],
        speed,
        0
      );
      // The target can include a predicted lead. Repeating that same
      // destination or turning in place does not correct a position.
      if (distance >= 8) return refrRealPos;
    }
  }
};

const teleportIfNeed = (refr: ObjectReference, m: Transform) => {
  if (
    isInDifferentWorldOrCell(refr, m.worldOrCell) ||
    (!refr.is3DLoaded() && isInDifferentExteriorCell(refr, m.pos))
  ) {
    throw new RespawnNeededError("needs to be respawned");
  }
  return false;
};

const cellWidth = 4096;

const isInDifferentExteriorCell = (refr: ObjectReference, pos: NiPoint3) => {
  const currentPos = ObjectReferenceEx.getPos(refr);
  const playerPos = ObjectReferenceEx.getPos(Game.getPlayer() as Actor);
  const targetDistanceToPlayer = ObjectReferenceEx.getDistance(playerPos, pos);
  const currentDistanceToPlayer = ObjectReferenceEx.getDistance(playerPos, currentPos);
  return currentDistanceToPlayer > cellWidth && targetDistanceToPlayer <= cellWidth;
};

const isInDifferentWorldOrCell = (
  refr: ObjectReference,
  worldOrCell: number
) => {
  return worldOrCell !== ObjectReferenceEx.getWorldOrCell(refr);
};
