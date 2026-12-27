import { MsgType } from "../../messages";
import { ConnectionMessage } from "../events/connectionMessage";
import { FinishSpSnippetMessage } from "../messages/finishSpSnippetMessage";
import { SpSnippetMessage } from "../messages/spSnippetMessage";
import { ClientListener, CombinedController, Sp } from "./clientListener";

// TODO: refactor worldViewMisc into service
import { remoteIdToLocalId } from '../../view/worldViewMisc';
import { logError, logTrace } from "../../logging";
import { WorldView } from "../../view/worldView";
import { noteServerSpells } from "../../sync/spell";

export class SpSnippetService extends ClientListener {
  // THORNSWOOD (Thornswood #8190). The same effect can play twice on
  // one source. Server handles name plays, not local engine instance IDs.
  private readonly soundInstances = new Map<number, number>();

  private stopSound(handle: number): void {
    const instance = this.soundInstances.get(handle);
    if (instance !== undefined) {
      this.soundInstances.delete(handle);
      this.sp.Sound.stopInstance(instance);
    }
  }

  constructor(private sp: Sp, private controller: CombinedController) {
    super();
    this.controller.emitter.on("spSnippetMessage", (e) => this.onSpSnippetMessage(e));
    const stopAll = () => {
      this.soundInstances.forEach((_, handle) => this.stopSound(handle));
    };
    this.controller.emitter.on("connectionAccepted", stopAll);
    this.controller.emitter.on("connectionDisconnect", stopAll);
    this.spAny = sp as Record<string, any>;
  }

  private onSpSnippetMessage(event: ConnectionMessage<SpSnippetMessage>): void {
    const msg = event.message;

    this.controller.once('update', async () => {
      this.run(msg)
        .then((res) => {
          const isNoResultSnippet = msg.snippetIdx === 0xffffffff;
          if (isNoResultSnippet) {
            return;
          }

          if (res === undefined) {
            res = null;
          }

          if (res !== null
            && typeof res !== "number"
            && typeof res !== "string"
            && typeof res !== "boolean") {
            logError(this, `Unsupported SpSnippet result type '${typeof res}'`)
            return;
          }

          const message: FinishSpSnippetMessage = res === null ? {
            t: MsgType.FinishSpSnippet,
            snippetIdx: msg.snippetIdx
          }
            : {
              t: MsgType.FinishSpSnippet,
              returnValue: res,
              snippetIdx: msg.snippetIdx,
            }

          this.controller.emitter.emit("sendMessage", {
            message: message,
            reliability: "reliable"
          });
        })
        .catch((e) => {
          logError(this, 'SpSnippet ' + msg.class + ' ' + msg.function + ' failed ' + e);
        });
    });
  }

  private async run(snippet: SpSnippetMessage): Promise<unknown> {
    const functionLowerCase = snippet.function.toLowerCase();
    const classLowerCase = snippet.class.toLowerCase();

    // The server sends a handle after the source. Only the source goes
    // to Sound.play. Remember its result before a stop in the same frame.
    if (classLowerCase === "sound") {
      if (functionLowerCase === "stopinstance") {
        this.stopSound(snippet.arguments[0]);
        return;
      }
      if (functionLowerCase === "play" && snippet.arguments.length === 2) {
        const [origin, handle] = snippet.arguments;
        const id = remoteIdToLocalId(snippet.selfId);
        const sound = this.sp.Sound.from(this.sp.Game.getFormEx(id));
        const source = this.deserializeArg(origin);
        if (!sound || !source || !Number.isInteger(handle) || handle <= 0) return;
        this.stopSound(handle);
        const instance = sound.play(source);
        if (Number.isInteger(instance) && instance >= 0) {
          // Match PapyrusSound's bound for one-shots without a stop call.
          if (this.soundInstances.size >= 4096) {
            const oldest = this.soundInstances.keys().next().value;
            if (oldest !== undefined) this.soundInstances.delete(oldest);
          }
          this.soundInstances.set(handle, instance);
        }
        return;
      }
    }

    // THORNSWOOD (#8180). A spell the server puts on this person is one it
    // owns, so the next spawn (a character switch) takes it off again before
    // that character's list goes on. sync/spell.ts removeAllSpells.
    if (classLowerCase === "actor" && functionLowerCase === "addspell"
      && snippet.selfId && remoteIdToLocalId(snippet.selfId) === 0x14) {
      const arg = snippet.arguments[0];
      if (arg && typeof arg === "object" && typeof arg.formId === "number") {
        noteServerSpells([remoteIdToLocalId(arg.formId)]);
      }
    }

    // keep in sync with remoteServer.ts
    if (classLowerCase === "objectreference") {
      if (functionLowerCase === "setdisplayname") {
        let newName = snippet.arguments[0];
        if (typeof newName === "string") {
          const selfId = remoteIdToLocalId(snippet.selfId);
          const self = this.sp.ObjectReference.from(this.sp.Game.getFormEx(selfId));

          const replaceValue = self?.getBaseObject()?.getName();

          if (replaceValue !== undefined) {
            newName = newName.replace(/%original_name%/g, replaceValue);
            snippet.arguments[0] = newName;
          } else {
            logError(this, "Couldn't get a replaceValue for SetDisplayName, snippet.selfId was", snippet.selfId.toString(16));
          }
        } else {
          logError(this, "Encountered SetDisplayName with non-string argument", newName);
        }
      }
    }

    if (classLowerCase === "game") {
      if (functionLowerCase === "showracemenu" || functionLowerCase === "showlimitedracemenu") {
        logTrace(this, "showracemenu called");
        const worldView = this.controller.lookupListener(WorldView);
        worldView.setFormViewUpdateAllowed(false);

        logTrace(this, "Waiting 1.0s before calling showracemenu");
        this.sp.Utility.wait(1.0).then(() => {
          this.runStatic(snippet);
          worldView.waitGameTimeAndAllowFormViewUpdate(1.0);
        });
        return;
      }
    }

    if (classLowerCase === "skymphacks") {
      if (functionLowerCase === "additem" || functionLowerCase === "removeitem") {
        const form = this.sp.Form.from(this.deserializeArg(snippet.arguments[0]));
        if (form === null) {
          logError(this, "Unable to find form with id " + snippet.arguments[0].formId.toString(16));
          return;
        }

        const sign = snippet.function === "AddItem" ? "+" : "-";
        const count = snippet.arguments[1];

        let soundId = 0x334ab;
        if (form.getFormID() !== 0xf) {
          soundId = 0x14115;
        }

        const sound = this.sp.Sound.from(this.sp.Game.getFormEx(soundId));
        if (sound !== null) {
          const name = form.getName();
          if (name.trim() === "") {
            logTrace(this, "Sound will not be played because item has no name")
          } else {
            sound.play(this.sp.Game.getPlayer());
          }
        } else {
          logError(this, "Unable to find sound with id " + soundId.toString(16));
        }

        if (count <= 0) {
          logError(this, "Positive count expected, got " + count.toString());
        } else {
          const name = form.getName();
          if (name.trim() === "") {
            logTrace(this, "Notification will not be shown because item has no name")
          } else {
            this.sp.Debug.notification(sign + " " + name + " (" + count + ")");
          }
          logTrace(this, sign + " " + name + " (" + count + ")");
        }
      } else throw new Error("Unknown SkympHack - " + snippet.function);
      return;
    }
    return snippet.selfId ? this.runMethod(snippet) : this.runStatic(snippet);
  };

  private deserializeArg(arg: any) {
    // THORNSWOOD (Thornswood #9919). None: the server sends it as nothing.
    if (arg === null || arg === undefined) {
      return null;
    }
    if (typeof arg === "object") {
      const formId = remoteIdToLocalId(arg.formId);
      const form = this.sp.Game.getFormEx(formId);
      let cl = this.spAny[arg.type];
      if (!cl) {
        const matchingKey = Object.keys(this.spAny).find((key) => {
          return key.toLowerCase() === arg.type.toLowerCase();
        });
        if (matchingKey) {
          cl = this.spAny[matchingKey];
        }
      }
      if (!cl) {
        throw new Error(`deserializeArg - Class ${arg.type} not found`);
      }
      const gameObject = cl.from(form);
      return gameObject;
    }
    return arg;
  };

  private async runMethod(snippet: SpSnippetMessage): Promise<unknown> {
    const selfId = remoteIdToLocalId(snippet.selfId);
    const self = this.sp.Game.getFormEx(selfId);
    if (!self)
      throw new Error(
        `Unable to find form with id ${selfId.toString(16)}`,
      );
    let cl = this.spAny[snippet.class];
    if (!cl) {
      const matchingKey = Object.keys(this.spAny).find((key) => {
        return key.toLowerCase() === snippet.class.toLowerCase();
      });
      if (matchingKey) {
        cl = this.spAny[matchingKey];
      }
    }
    if (!cl) {
      throw new Error(`runMethod - Class ${snippet.class} not found, found`);
    }

    const selfCasted = cl.from(self);
    if (!selfCasted)
      throw new Error(
        `Form ${selfId.toString(16)} is not instance of ${snippet.class}, form type is ${self.getType()}`,
      );
    const f = selfCasted[snippet.function];
    return await f.apply(
      selfCasted,
      snippet.arguments.map((arg) => this.deserializeArg(arg)),
    );
  };

  private async runStatic(snippet: SpSnippetMessage): Promise<unknown> {
    const papyrusClass = this.spAny[snippet.class];
    return await papyrusClass[snippet.function](
      ...snippet.arguments.map((arg) => this.deserializeArg(arg)),
    );
  };

  private spAny: Record<string, any>;
};
