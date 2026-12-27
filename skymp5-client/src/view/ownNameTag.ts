import { Actor, Game } from "skyrimPlatform";
import { FormModel } from "./model";
import { NameTag } from "./nameTag";

// Game.getCameraState: the states that look at this game's own character from
// outside. Left out are first person (0), VATS (2), the free camera (3), iron
// sights (4), the move from one state to the next (6) and the Tab menu (7).
const OUTSIDE_CAMERAS = new Set([
  1,  // the slow turn round somebody who stands still
  5,  // furniture
  8,  // third person
  9,  // third person
  10, // on a horse
  11, // bleeding out
  12, // on a dragon
]);

/*
  THORNSWOOD (Thornswood #9832). YOUR OWN NAME OVER YOUR OWN HEAD.

  A name was drawn only by a FormView, and FormViewArray makes none for this
  game's own character: a view is a second body the server moves, and the own
  character is the body somebody plays. So nobody saw their own name in third
  person. This draws it over the game's own character, from the name the
  server keeps for it.

  It shows as other people see it: not while sneaking, and not under an
  outfit that hides who is in it. F1 takes it down with every other name.
  thornswood-front.js sets globalThis.__thornswoodOwnName to false while
  Settings, Screen hides it, and while one of its windows is open: your
  character stands in the middle of the screen, and the name is drawn over the
  window. With nothing there it is shown.

  It is not in storage.idTextNickname, the table of other people's names:
  Thornswood colours and hides those by who they are to you, and none of that
  is about you. The number under a name is, so the text's id is in
  globalThis.__thornswoodOwnNameText while the name is drawn, and
  thornswood-front.js draws your number under it (Thornswood #10240).
*/
export class OwnNameTag {
  update(form: FormModel | undefined): void {
    const name = form?.appearance?.name;
    const player = name ? Game.getPlayer() : null;
    if (!name || !player || !this.isShown(player)) {
      this.remove();
      return;
    }
    if (this.name !== name) {
      this.name = name;
      this.tag.setName(name);
    }
    this.tag.draw(player, 0, () => name);
  }

  remove(): void {
    this.tag.remove();
  }

  private isShown(player: Actor): boolean {
    return (globalThis as any).__thornswoodOwnName !== false
      && OUTSIDE_CAMERAS.has(Game.getCameraState())
      && player.is3DLoaded()
      && !player.isSneaking()
      && !NameTag.isHiddenByOutfit(player);
  }

  private tag = new NameTag(
    (textId) => { (globalThis as any).__thornswoodOwnNameText = textId; },
    () => { delete (globalThis as any).__thornswoodOwnNameText; }
  );
  private name = "";
}
