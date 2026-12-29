import { Form, Menu } from "skyrimPlatform";

import { WorldModel } from './model';
import { FormView } from './formView';
import { FormViewArray } from './formViewArray';
import { OwnNameTag } from './ownNameTag';
import { PlayerCharacterDataHolder } from './playerCharacterDataHolder';
import { ClientListener, CombinedController, Sp } from '../services/services/clientListener';
import { logTrace } from "../logging";
import { SinglePlayerService } from "../services/services/singlePlayerService";
import { RemoteServer } from "../services/services/remoteServer";

export class WorldView extends ClientListener {
  constructor(private sp: Sp, private controller: CombinedController) {
    super();

    controller.on("update", () => this.onUpdate());
    controller.once("update", () => this.onceUpdate());
    // Names are drawn over whatever is on screen. While one of these is, your
    // character is not. A load is not one of them: this is told of the Loading
    // Menu only after the load, so the engine draws no text while the game
    // loads or fades (skyrim-platform's LoadingScreen.h, Thornswood #10187).
    const notTheWorld: string[] = [Menu.Main, Menu.Map];
    controller.on("menuOpen", (e) => {
      if (notTheWorld.includes(e.name)) {
        this.worldCoveredBy.add(e.name);
        this.state.ownNameTag.remove();
      }
    });
    controller.on("menuClose", (e) => this.worldCoveredBy.delete(e.name));

    this.state = this.makeEmptyState();

    const oldView = this.sp.storage["view"];

    // can't use instanceof here because each hot reload creates a new class
    this.oldView = typeof oldView === "object" ? oldView as WorldView : undefined;

    this.sp.storage["view"] = this;
  }

  getRemoteRefrId(clientsideRefrId: number): number {
    return this.state.formViews.getRemoteRefrId(clientsideRefrId);
  }

  isPersonCopy(clientsideRefrId: number): boolean {
    return this.state.formViews.isPersonCopy(clientsideRefrId);
  }

  isServerNpcCopy(clientsideRefrId: number): boolean {
    return this.state.formViews.isServerNpcCopy(clientsideRefrId);
  }

  getLocalRefrId(remoteRefrId: number): number {
    return this.state.formViews.getLocalRefrId(remoteRefrId);
  }

  syncFormArray(model: WorldModel) {
    const { settings } = this.sp;
    const showMe = settings['skymp5-client']['show-me'];
    this.state.formViews.syncFormView(model, !!showMe);
  }

  destroy() {
    this.state.formViews.resize(0);
    this.state.ownNameTag.remove();
    this.state.cloneFormViews.resize(0); // Recenrly added, not tested if it's needed
    this.state = this.makeEmptyState();
  }

  getFormViews() {
    return this.state.formViews;
  }

  private onUpdate() {
    const observation = (globalThis as any).__thornswoodObservationStage;
    if (observation && observation !== 'restoring') return;
    // THORNSWOOD (Thornswood #10755). The main menu is out of the world, and the
    // model still holds who stood around you there until the next connection.
    // The game has nowhere to put them: placeAtMe hands nothing back, and the
    // update stopped at that on every frame (258 times in one change of
    // character). So their views end with the world they were in.
    if (this.worldCoveredBy.has(Menu.Main)) {
      this.state.formViews.resize(0);
      this.state.cloneFormViews.resize(0);
      this.state.pcWorldOrCell = 0;
      return;
    }
    this.resetAllFormViewsIfPlayerChangedWorld();

    const singlePlayerService = this.controller.lookupListener(SinglePlayerService);
    if (!singlePlayerService.isSinglePlayer) {
      const modelSource = this.controller.lookupListener(RemoteServer);
      this.updateWorld(modelSource.getWorldModel());
    }
  }

  private onceUpdate() {
    if (this.oldView) {
      this.oldView.destroy();
      this.oldView = undefined;
      logTrace(this, 'Previous View destroyed');
    }
    this.waitGameTimeAndAllowFormViewUpdate(1.0);
  }

  private resetAllFormViewsIfPlayerChangedWorld() {
    const state = this.state;
    const pc = this.sp.Game.getPlayer();
    // During a load screen the player has neither a worldspace nor a cell, and
    // this runs every update tick. Casting null to Form and calling getFormID
    // on it threw once per tick, and because the whole update callback aborts
    // there, no form view got updated for as long as it lasted: other players
    // simply do not appear.
    const worldOrCell = pc ? pc.getWorldSpace() || pc.getParentCell() : null;
    if (!worldOrCell) {
      return;
    }
    const pcWorldOrCell = (worldOrCell as Form).getFormID();
    if (state.pcWorldOrCell !== pcWorldOrCell) {
      if (state.pcWorldOrCell) {
        logTrace(this, 'Reset all form views');
        state.formViews.resize(0);
        state.cloneFormViews.resize(0);
      }
      state.pcWorldOrCell = pcWorldOrCell;
    }
  }

  // Work around showRaceMenu issue
  // Default nord in Race Menu will have very ugly face
  // If other players are spawning when we show this menu
  // TODO: separate listener
  public waitGameTimeAndAllowFormViewUpdate(seconds: number) {
    // Wait 1s game time (time spent in Race Menu isn't counted)
    this.sp.Utility.wait(seconds).then(() => {
      this.state.allowUpdate = true;
      logTrace(this, 'Update is now allowed');
    });
  }

  public setFormViewUpdateAllowed(allowed: boolean) {
    this.state.allowUpdate = allowed;
    logTrace(this, 'Update is now', allowed ? 'allowed' : 'disallowed');
  }

  private updateWorld(model: WorldModel): void {
    const { settings } = this.sp;
    const state = this.state;

    if (!state.allowUpdate) {
      model = {
        forms: [],
        playerCharacterFormIdx: model.playerCharacterFormIdx,
        playerCharacterRefrId: model.playerCharacterRefrId
      }
    }

    const skipUpdates = settings['skymp5-client']['skipUpdates'];

    // skip 50% of updates if specified in the settings
    state.counter = !state.counter;
    if (state.counter && skipUpdates) {
      return;
    }

    state.formViews.resize(model.forms.length);

    const showMe = settings['skymp5-client']['show-me'];
    const showClones = settings['skymp5-client']['show-clones'];

    PlayerCharacterDataHolder.updateData();

    // THORNSWOOD (Thornswood #8987): nobody else in the race menu's view.
    const peopleHidden = !!this.sp.Ui.isMenuOpen('RaceSex Menu');
    state.formViews.updateAll(model, !!showMe, false, peopleHidden);

    // THORNSWOOD (Thornswood #9832): and your own name over your own head,
    // but not while you change your face.
    if (FormView.isDisplayingNicknames && !peopleHidden && this.worldCoveredBy.size === 0) {
      state.ownNameTag.update(model.forms[model.playerCharacterFormIdx]);
    } else {
      state.ownNameTag.remove();
    }

    if (showClones) {
      state.cloneFormViews.updateAll(model, false, true, peopleHidden);
    } else {
      state.cloneFormViews.resize(0);
    }
  }

  private makeEmptyState() {
    return {
      formViews: new FormViewArray(),
      cloneFormViews: new FormViewArray(),
      ownNameTag: new OwnNameTag(),
      allowUpdate: false,
      pcWorldOrCell: 0,
      counter: false,
    }
  }

  private state: {
    formViews: FormViewArray;
    cloneFormViews: FormViewArray;
    ownNameTag: OwnNameTag;
    allowUpdate: boolean;
    pcWorldOrCell: number;
    counter: boolean;
  };

  // The menus of notTheWorld that are open.
  private worldCoveredBy = new Set<string>();

  private oldView?: WorldView;
}
