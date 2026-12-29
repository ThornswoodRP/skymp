import { Game, Utility, printConsole, createText, setTextSize } from "skyrimPlatform";
import { getScreenResolution } from "../../view/screenResolution";
import { ClientListener, CombinedController, Sp } from "./clientListener";
import { Mod } from "../messages_http/serverManifest";
import { logTrace } from "../../logging";
import { SettingsService } from "./settingsService";
import {
  ClientMods,
  evaluateLoadOrder,
  isStorefrontPlugin,
  screenNoticeForEval,
} from "./loadOrderCheck";

const STATE_KEY = 'loadOrderCheckState';

interface State {
  statusTextId?: number;
};

export class LoadOrderVerificationService extends ClientListener {
  constructor(private sp: Sp, private controller: CombinedController) {
    super();
    this.controller.once("update", () => this.onceUpdate());
  }

  private onceUpdate() {
    this.verifyLoadOrder();
  }

  private async verifyLoadOrder() {
    this.resetText();
    try {
      const settingsService = this.controller.lookupListener(SettingsService);
      const clientMods = this.getClientMods();
      const serverMods = await settingsService.getServerMods();
      const result = evaluateLoadOrder(clientMods, serverMods);

      if (result.kind === 'unreachable' || serverMods === null) {
        printConsole('Server mod list could not be fetched after retries.');
        const notice = screenNoticeForEval({ kind: 'unreachable' }, false)!;
        this.updateText(notice.text, notice.color, notice.clearDelay);
        return;
      }

      // THORNSWOOD PATCH (Thornswood #10741): only what does not match. Both
      // whole lists were written at every entry, some 220 lines each time.
      if (result.kind === 'tooFewClientMods' || result.kind === 'tooManyClientMods') {
        const server = result.list === 'light' ? serverMods.light! : serverMods.mods;
        const client = result.list === 'light' ? clientMods.light : clientMods.mods;
        printConsole(`Server has ${server.length} ${result.list} plugins, we have ${client.length}`);
        this.printOnlyIn('Only the server has', server, client);
        this.printOnlyIn('Only we have', client, server);
      }
      if (result.kind === 'mismatch' || result.kind === 'unmeasured') {
        const server = result.list === 'light' ? serverMods.light! : serverMods.mods;
        const client = result.list === 'light' ? clientMods.light : clientMods.mods;
        for (const i of result.indices) {
          printConsole(`${i}-th ${result.list} plugin (numbered from 0) ${result.kind === 'mismatch' ? 'does not match' : 'could not be measured'}.`);
          printConsole(`Server has ${JSON.stringify(server[i])}`);
          printConsole(`We have ${JSON.stringify(client[i])}`);
        }
      }
      const ignore = !!this.sp.settings['skymp5-client']?.['ignoreLoadOrderMismatch'];
      const notice = screenNoticeForEval(result, ignore);
      if (notice) this.updateText(notice.text, notice.color, notice.clearDelay);
    } catch (err) {
      printConsole(err);
      const notice = screenNoticeForEval({ kind: 'unavailable' }, false)!;
      this.updateText(notice.text, notice.color, notice.clearDelay);
    }
  };

  private getState(): State {
    if (typeof this.sp.storage[STATE_KEY] !== 'object') {
      return {};
    }
    return this.sp.storage[STATE_KEY] as State;
  };

  private setState(replacement: State) {
    const oldState = this.sp.storage[STATE_KEY] = this.getState();
    for (const [k, v] of Object.entries(replacement)) {
      (oldState as Record<string, any>)[k] = v;
    }
  };

  private resetText() {
    let { statusTextId } = this.getState();
    if (statusTextId) {
      this.sp.destroyText(statusTextId);
      statusTextId = undefined;
      this.setState({ statusTextId });
    }
  };

  private updateText(text: string, color: [number, number, number, number], clearDelay?: number) {
    const { width, height } = getScreenResolution();
    this.resetText();
    const statusTextId = createText(width / 2, height / 2, text, color);
    setTextSize(statusTextId, 0.5);
    this.setState({ statusTextId });
    if (clearDelay) {
      Utility.wait(clearDelay).then(() => this.resetText());
    }
  }

  private enumerateClientMods(getCount: (() => number), getAt: ((idx: number) => string)) {
    const result = [];
    for (let i = 0; i < getCount(); ++i) {
      const filename = getAt(i);
      const { crc32, size } = isStorefrontPlugin(filename) ? { crc32: 0, size: 0 } : this.getFileInfoSafe(filename);
      result.push({ filename, crc32, size });
    }
    return result;
  }

  // Both of the game's plugin lists: full plugins, then light plugins in
  // light index order.
  private getClientMods(): ClientMods {
    return {
      mods: this.enumerateClientMods(Game.getModCount, Game.getModName),
      light: this.enumerateClientMods(Game.getLightModCount, Game.getLightModName),
    };
  };

  private printOnlyIn(header: string, these: Mod[], others: Mod[]) {
    const known = new Set(others.map(mod => mod.filename.toLowerCase()));
    these.forEach((mod, i) => {
      if (!known.has(mod.filename.toLowerCase())) {
        printConsole(`${header}: #${i} ${JSON.stringify(mod)}`);
      }
    });
  };

  private getFileInfoSafe(filename: string) {
    try {
      return this.sp.getFileInfo(filename);
    } catch (e) {
      logTrace(this, `Failed to get file info for`, filename, e);
      return { crc32: 0, size: 0 };
    }
  }
}
