import { Actor, createText, destroyText, Keyword, NetImmerse, ObjectReference, setTextPos, setTextSize, setTextString, worldPointToScreenPoint } from "skyrimPlatform";
import type { NiPoint3 } from "../sync/movement";
import { getScreenResolution } from "./screenResolution";

/*
  THORNSWOOD (Thornswood #9832). ONE NAME OVER ONE HEAD.

  The text a name is drawn with, and where and how big it is. FormView holds
  one for each other person and OwnNameTag one for this game's own character,
  so both are drawn by the same lines. Who is shown a name, and when, is for
  the holder to say: draw() on every frame it shows, remove() on every other.
*/
export class NameTag {
  // Names are drawn up to this far away, in units.
  static readonly maxDrawDistance = 1000;

  // Something worn that hides the wearer's name from everybody.
  static isHiddenByOutfit(refr: ObjectReference): boolean {
    const actor = Actor.from(refr);
    if (!actor) {
      return false;
    }
    return actor.wornHasKeyword(Keyword.getKeyword('SweetHidePerson'));
  }

  constructor(
    private onCreate: (textId: number) => void = () => { },
    private onDestroy: (textId: number) => void = () => { }
  ) { }

  static headPosition(refr: ObjectReference): NiPoint3 {
    const headPart = "NPC Head [Head]";
    return [
      NetImmerse.getNodeWorldPositionX(refr, headPart, false),
      NetImmerse.getNodeWorldPositionY(refr, headPart, false),
      NetImmerse.getNodeWorldPositionZ(refr, headPart, false),
    ];
  }

  // getName is asked only when the text is made. setName changes it after.
  draw(refr: ObjectReference, distance: number, getName: () => string, head = NameTag.headPosition(refr)): void {
    const fullSizeDistance = 200;
    const headScreenPos = worldPointToScreenPoint([head[0], head[1], head[2] + 32])[0];
    const resolution = getScreenResolution();
    const textXPos = Math.round(headScreenPos[0] * resolution.width);
    const textYPos = Math.round((1 - headScreenPos[1]) * resolution.height);
    // Screen text has no perspective of its own. Keep it readable at
    // the edge of the visible range and avoid a resize for tiny movements.
    const progress = Math.max(0, distance - fullSizeDistance) /
      (NameTag.maxDrawDistance - fullSizeDistance);
    const size = (50 - Math.round(15 * progress)) / 100;

    if (!this.textId && headScreenPos[2] > 0) {
      this.textId = createText(textXPos, textYPos, getName(), [1, 1, 1, 0.8]);
      this.textX = textXPos;
      this.textY = textYPos;
      setTextSize(this.textId, size);
      this.textSize = size;
      this.onCreate(this.textId);
      return;
    }
    // Behind the camera.
    if (headScreenPos[2] < 0) {
      this.remove();
    }
    if (this.textId) {
      // #6254. This text has no native attachment. Project the head every
      // frame, but move the text only when it crosses a pixel boundary.
      if (this.textX !== textXPos || this.textY !== textYPos) {
        setTextPos(this.textId, textXPos, textYPos);
        this.textX = textXPos;
        this.textY = textYPos;
      }
      if (this.textSize !== size) {
        setTextSize(this.textId, size);
        this.textSize = size;
      }
    }
  }

  setName(name: string): void {
    if (this.textId) {
      setTextString(this.textId, name);
    }
  }

  remove(): void {
    if (this.textId) {
      this.onDestroy(this.textId);
      destroyText(this.textId);
      this.textId = undefined;
      this.textX = this.textY = undefined;
    }
  }

  private textId: number | undefined = undefined;
  private textX?: number;
  private textY?: number;
  private textSize = 0;
}
