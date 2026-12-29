import { FormModel } from "../../view/model";
import { setCastsQuietly } from "../../view/quietCasting";
import { ClientListener, CombinedController, Sp } from "./clientListener";
import { RemoteServer } from "./remoteServer";

const kOwnForm = 0x14;

/*
  THORNSWOOD (Thornswood #9823, Quiet Casting). The server says whose spells
  make no sound (castsQuietly). This is one's own character; everybody else's
  copy is FormView's.

  skyrim-platform keeps its list over a reload of this script, so the first
  word after one is said whatever it is.
*/
export class QuietCastingService extends ClientListener {
  constructor(private sp: Sp, private controller: CombinedController) {
    super();
    this.controller.on("update", () => this.onUpdate());
  }

  private onUpdate(): void {
    const world = this.controller.lookupListener(RemoteServer).getWorldModel();
    const own = world.forms[world.playerCharacterFormIdx] as (FormModel | undefined);
    if (!own) {
      return;
    }
    const quiet = own.castsQuietly === true;
    if (quiet !== this.said) {
      this.said = quiet;
      setCastsQuietly(kOwnForm, quiet);
    }
  }

  private said: boolean | undefined = undefined;
}
