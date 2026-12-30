import { FormView } from "./formView";
import { FormModel, WorldModel } from "./model";
import { NiPoint3 } from "../sync/movement";
import { SpApiInteractor } from "../services/spApiInteractor";
import { GamemodeUpdateService } from "../services/services/gamemodeUpdateService";

export class FormViewArray {
  updateForm(form: FormModel, i: number, isCloneView = false) {
    let view = this.formViews[i];
    // THORNSWOOD (#6492). A reconnect can refill a slot before a world tick
    // sees it empty. A view and its name tag belong to its original reference.
    if (view && view.getRemoteRefrId() !== form.refrId) {
      this.destroyForm(i);
      view = undefined;
    }
    if (!view) {
      this.formViews[i] = new FormView(form.refrId, isCloneView);
    } else {
      view.update(form);
    }
  }

  destroyForm(i: number) {
    const formView = this.formViews[i];
    if (formView === undefined) {
      return;
    }

    formView.destroy();
    this.formViews[i] = undefined;
  }

  resize(newSize: number) {
    if (this.formViews.length > newSize) {
      this.formViews.slice(newSize).forEach((v) => v && v.destroy());
    }
    this.formViews.length = newSize;
  }

  /*
    THORNSWOOD (Thornswood #8987). peopleHidden is true while this game's
    RaceSex Menu is open (WorldView.updateWorld): every other person is not
    drawn, and is drawn again on the first frame after it shuts. Each new
    character stands on the creation hall's one marker, so somebody else
    being made at the same moment stood in the race menu's camera, their
    hair filling the screen over the race list (13 Dec Main playtest). A
    person is a form with an appearance; NPCs and objects stay, so an NPC
    this game hosts is not dropped by a face change in the world.
  */
  updateAll(model: WorldModel, showMe: boolean, isCloneView: boolean, peopleHidden: boolean = false) {
    const gamemodeUpdateService = SpApiInteractor.getControllerInstance().lookupListener(GamemodeUpdateService);
    gamemodeUpdateService.setFormViewArray(this);

    const forms = model.forms;
    const n = forms.length;
    const now = Date.now();
    for (let i = 0; i < n; ++i) {
      const form = forms[i];

      if (!form || (model.playerCharacterFormIdx === i && !showMe)) {
        this.destroyForm(i);
        continue;
      }

      if (peopleHidden && model.playerCharacterFormIdx !== i && form.appearance) {
        this.destroyForm(i);
        continue;
      }

      // THORNSWOOD (Thornswood #6254). A view with nothing to do this frame
      // is left alone (FormView.wants). Every view was updated every frame,
      // changed or not.
      const view = this.formViews[i];
      if (view && view.getRemoteRefrId() === form.refrId && !view.wants(form, now)) {
        view.drawEachFrame(form);
        continue;
      }

      let realPos: NiPoint3 | undefined = undefined;
      const offset = model.playerCharacterFormIdx === i || isCloneView;

      if (offset && form.movement) {
        realPos = form.movement.pos;
        form.movement.pos = [
          realPos[0] + 128,
          realPos[1] + 128,
          realPos[2],
        ];
      }

      if (isCloneView) {
        // Prevent using the same refr by normal and clone views
        if (!form.refrId || form.refrId >= 0xff000000) {
          const backup = form.isHostedByOther;
          form.isHostedByOther = true;
          // TODO: Explain why do not GamemodeApiSupport.setI(i); here
          this.updateForm(form, i, true);
          form.isHostedByOther = backup;
        }
      } else {
        gamemodeUpdateService.setI(i);
        this.updateForm(form, i);
      }

      if (offset && form.movement && realPos) {
        form.movement.pos = realPos;
      }
    }
  }

  syncFormView(model: WorldModel, showMe: boolean,) {
    for (let i = 0; i < model.forms.length; ++i) {
      if (!model.forms[i] || (model.playerCharacterFormIdx === i && !showMe)) {
        this.destroyForm(i);
        continue;
      }
    }
  }

  getRemoteRefrId(clientsideRefrId: number): number {
    if (clientsideRefrId < 0xff000000)
      throw new Error("This function is only for 0xff forms");
    const formView = this.formViews.find((formView?: FormView) => {
      return formView && formView.getLocalRefrId() === clientsideRefrId;
    });
    return formView ? formView.getRemoteRefrId() : 0;
  }

  // THORNSWOOD (Thornswood #8993). Whether the reference drawn here with
  // this id is another person's character.
  isPersonCopy(clientsideRefrId: number): boolean {
    const formView = this.formViews.find((formView?: FormView) => {
      return formView && formView.getLocalRefrId() === clientsideRefrId;
    });
    return formView ? formView.isPersonCopy() : false;
  }

  // THORNSWOOD (Thornswood #10192). Whether the reference drawn here with
  // this id is an NPC the server runs.
  isServerNpcCopy(clientsideRefrId: number): boolean {
    const formView = this.formViews.find((formView?: FormView) => {
      return formView && formView.getLocalRefrId() === clientsideRefrId;
    });
    return formView ? formView.isServerNpcCopy() : false;
  }

  getLocalRefrId(remoteRefrId: number): number {
    if (remoteRefrId < 0xff000000)
      throw new Error("This function is only for 0xff forms");
    const formView = this.formViews.find((formView?: FormView) => {
      return formView && formView.getRemoteRefrId() === remoteRefrId;
    });
    return formView ? formView.getLocalRefrId() : 0;
  }

  getNthFormView(i: number): FormView | undefined {
    return this.formViews[i];
  }

  getFormViewsArrayLength(): number {
    return this.formViews.length;
  }

  private formViews = new Array<FormView | undefined>();
}
