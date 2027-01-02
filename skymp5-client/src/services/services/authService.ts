import * as crypto from "crypto";
import * as fs from "fs";
import { CharacterSelectionPreview } from "./characterSelectionPreview";
import { AuthGameData, RemoteAuthGameData, authGameDataStorageKey } from "../../features/authModel";
import { FunctionInfo } from "../../lib/functionInfo";
import { ClientListener, CombinedController, Sp } from "./clientListener";
import { BrowserMessageEvent, Menu, browser } from "skyrimPlatform";
import { AuthNeededEvent } from "../events/authNeededEvent";
import { BrowserWindowLoadedEvent } from "../events/browserWindowLoadedEvent";
import { TimersService } from "./timersService";
import { MasterApiAuthStatus } from "../messages_http/masterApiAuthStatus";
import { logTrace, logError } from "../../logging";
import { ConnectionMessage } from "../events/connectionMessage";
import { CreateActorMessage } from "../messages/createActorMessage";
import { CustomPacketMessage } from "../messages/customPacketMessage";
import { NetworkingService, connectionDeniedStorageKey } from "./networkingService";
import { MsgType } from "../../messages";
import { ConnectionDenied } from "../events/connectionDenied";
import { SettingsService } from "./settingsService";
import { isThornswoodNonce, readThornswoodJoinPass, thornswoodJoinPassStorageKey, thornswoodLoginMac } from "../../features/thornswoodLoginProof";

// for browsersideWidgetSetter
declare const window: any;

// Constants used on both client and browser side (see browsersideWidgetSetter)
const events = {
  openDiscordOauth: 'openDiscordOauth',
  authAttempt: 'authAttemptEvent',
  openGithub: 'openGithub',
  openPatreon: 'openPatreon',
  clearAuthData: 'clearAuthData',
  updateRequired: 'updateRequired',
  backToLogin: 'backToLogin',
  joinDiscord: 'joinDiscord'
};

// Vaiables used on both client and browser side (see browsersideWidgetSetter)
let browserState = {
  comment: '',
  failCount: 9000,
  loginFailedReason: '',
};
let authData: RemoteAuthGameData | null = null;

const translations = {
  "ru": {
    loginViaDiscord: 'войдите через discord',
    joinDiscordServer: 'вступите в discord сервер',
    banned: 'вы забанены',
    whatWasThat: 'что это было?',
    openingBrowser: 'открываем браузер...',
    loginFirst: 'сначала войдите',
    linkedSuccessfully: 'привязан успешно',
    connecting: 'подключение',
    joinPassRefused: 'пропуск от лаунчера для этого персонажа не принят, выберите персонажа снова',
    joinUpdate: 'закройте Skyrim, обновите лаунчер и снова нажмите «Играть».',
    joinVersionUnavailable: 'сервер не смог проверить версию лаунчера. Попробуйте снова через минуту.',
    technicalIssues: 'технические шоколадки\nпопробуйте еще раз\nпожалуйста\nили напишите нам в discord',
    authorization: 'Авторизация',
    notAuthorized: 'не авторизирован',
    changeAccount: 'сменить аккаунт',
    loginViaSkymp: 'войти через skymp',
    play: 'Играть',
    loginOrChangeHint: 'Вы можете войти или поменять аккаунт',
    connectToServer: 'Подключиться к игровому серверу',
    updateCaption: 'новинка',
    updateAvailable: 'ура! вышло обновление',
    downloadAt: 'спешите скачать на',
    openSkympNet: 'открыть skymp.net',
    updateDownloadHint: 'Перейти на страницу скачивания обновления',
    oops: 'упс',
    join: 'вступить',
    back: 'назад',
  },
  "en": {
    loginViaDiscord: 'log in via Discord',
    joinDiscordServer: 'join the Discord server',
    banned: 'you are banned',
    whatWasThat: 'what was that?',
    openingBrowser: 'opening browser...',
    loginFirst: 'log in first',
    linkedSuccessfully: 'linked successfully',
    connecting: 'connecting',
    joinPassRefused: 'the pass the launcher got for this character was not accepted, so pick your character again',
    joinUpdate: 'close Skyrim, update the launcher, then press Play again.',
    joinVersionUnavailable: 'the server could not check the launcher version. Try again in a minute.',
    technicalIssues: 'technical difficulties\nplease try again\nor contact us on Discord',
    authorization: 'Authorization',
    notAuthorized: 'not authorized',
    changeAccount: 'change account',
    loginViaSkymp: 'log in via skymp',
    play: 'Play',
    loginOrChangeHint: 'You can log in or change your account',
    connectToServer: 'Connect to game server',
    updateCaption: 'Update',
    updateAvailable: 'a new update is available!',
    downloadAt: 'download it at',
    openSkympNet: 'open skymp.net',
    updateDownloadHint: 'Go to the update download page',
    oops: 'oops',
    join: 'join',
    back: 'back',
  },
} as const;

type TranslationStrings = { [K in keyof typeof translations['ru']]: string };

let strings: TranslationStrings = translations['en'];

try {
  const lang = fs.readFileSync('./Data/Platform/Distribution/locale', 'utf8').trim();
  if (lang in translations) {
    strings = translations[lang as keyof typeof translations];
    const src = `window.setLanguage(${lang})`;
    browser.executeJavaScript(src);
  }
} catch {
  // locale file not found or unreadable, default to 'en'
}

export class AuthService extends ClientListener {
  private preview?: CharacterSelectionPreview;
  constructor(private sp: Sp, private controller: CombinedController) {
    super();

    this.controller.emitter.on("authNeeded", (e) => this.onAuthNeeded(e));
    this.controller.emitter.on("browserWindowLoaded", (e) => this.onBrowserWindowLoaded(e));
    this.controller.emitter.on("createActorMessage", (e) => this.onCreateActorMessage(e));
    this.controller.emitter.on("connectionAccepted", () => this.handleConnectionAccepted());
    this.controller.emitter.on("connectionDenied", (e) => this.handleConnectionDenied(e));
    this.controller.emitter.on("customPacketMessage", (e) => this.onCustomPacketMessage(e));
    this.controller.on("browserMessage", (e) => this.onBrowserMessage(e));
    this.controller.on("tick", () => this.onTick());
    this.controller.once("update", () => this.onceUpdate());
  }

  private onAuthNeeded(e: AuthNeededEvent) {
    logTrace(this, `Received authNeeded event`);

    const settingsGameData = this.sp.settings["skymp5-client"]["gameData"] as any;

    // THORNSWOOD PATCH: the character is chosen at the main menu, not in the
    // settings file. With gameData.chooseAtMenu set, wait for the page to say
    // which profile ('thornswood', 'select', profileId over browserMessage),
    // and log in only as that profile, however long the menu is up.
    //
    // There is no fallback to gameData.profileId (Thornswood #7687). There
    // was one, after three minutes, for a page that never answered. But the
    // server lets in only a profile with a join pass (#937), and the launcher
    // fetches a pass only for a character picked here, so a login nobody
    // picked never has one: on main on 27 Nov a game left at the menu logged
    // in as the last character played after three minutes and was dropped
    // 180 s later with no valid join pass. A game nobody picks a character in
    // stays at the menu, where Skyrim's own Quit closes it.
    if (settingsGameData?.chooseAtMenu) {
      this.authNeededSeen = true;
      // Thornswood #8178: a pick the page made before this wait began was
      // held for it (onBrowserMessage), so it is taken now rather than lost.
      if (this.menuChoiceHeld > 0) {
        const chosen = this.menuChoiceHeld;
        this.menuChoiceHeld = 0;
        logTrace(this, `chooseAtMenu is set and the menu's choice came before it, profileId =`, chosen);
        const enter = () => this.controller.emitter.emit("authAttempt", { authGameData: { local: { profileId: chosen } } });
        if (this.preview) this.preview.stop(enter); else enter();
        return;
      }
      logTrace(this, `chooseAtMenu is set, waiting for the menu's choice`);
      this.menuChoiceWaiting = true;
      this.setListenBrowserMessage(true, 'chooseAtMenu set in settings');
      return;
    }
    this.authNeededSeen = true;

    const isOfflineMode = Number.isInteger(settingsGameData?.profileId);
    if (isOfflineMode) {
      logTrace(this, `Offline mode detected in settings, emitting auth event with authGameData.local`);
      this.controller.emitter.emit("authAttempt", { authGameData: { local: { profileId: settingsGameData.profileId } } });
    } else {
      logTrace(this, `No offline mode detectted in settings, regular auth needed`);
      this.setListenBrowserMessage(true, 'authNeeded event received');

      this.trigger.authNeededFired = true;
      if (this.trigger.conditionMet) {
        this.onBrowserWindowLoadedAndOnlineAuthNeeded();
      }
    }
  }

  private onBrowserWindowLoaded(e: BrowserWindowLoadedEvent) {
    logTrace(this, `Received browserWindowLoaded event`);

    this.trigger.browserWindowLoadedFired = true;
    if (this.trigger.conditionMet) {
      this.onBrowserWindowLoadedAndOnlineAuthNeeded();
    }
  }

  private onCreateActorMessage(e: ConnectionMessage<CreateActorMessage>) {
    if (e.message.isMe) {
      if (this.authDialogOpen) {
        logTrace(this, `Received createActorMessage for self, resetting widgets`);
        this.sp.browser.executeJavaScript('window.skyrimPlatform.widgets.set([]);');
        this.authDialogOpen = false;
      } else {
        logTrace(this, `Received createActorMessage for self, but auth dialog was not open so not resetting widgets`);
      }
    }

    this.loggingStartMoment = 0;
    this.thornswoodClockHeld = false;
    this.authAttemptProgressIndicator = false;
  }

  private onCustomPacketMessage(event: ConnectionMessage<CustomPacketMessage>): void {
    const msg = event.message;

    let msgContent: Record<string, unknown> = {};

    try {
      msgContent = JSON.parse(msg.contentJsonDump);
    } catch (e) {
      if (e instanceof SyntaxError) {
        logError(this, "onCustomPacketMessage failed to parse JSON", e.message, "json:", msg.contentJsonDump);
        return;
      } else {
        throw e;
      }
    }

    switch (msgContent["customPacketType"]) {
      // THORNSWOOD PATCH (Thornswood #1320): the server asks this login to
      // prove its join pass on this connection. Answered once the front
      // plugin has put the pass in storage (see answerThornswoodChallenge).
      case 'thornswoodLoginChallenge':
        if (isThornswoodNonce(msgContent["n"])) {
          this.thornswoodChallenge = msgContent["n"] as string;
          this.thornswoodChallengeWaitSaid = false;
          this.answerThornswoodChallenge();
        } else {
          logError(this, 'thornswoodLoginChallenge without a nonce');
        }
        break;
      // THORNSWOOD PATCH (Thornswood #10495): the gamemode refused this
      // login over its join pass. The reason is left where an engine-level
      // refusal is (networkingService.ts, connectionDeniedStorageKey), so
      // thornswood-front.js takes the game back to the character choice with
      // it, and the connection is closed on the next tick, as there.
      case 'thornswoodLoginRefused': {
        logTrace(this, 'thornswoodLoginRefused received');
        this.thornswoodChallenge = null;
        this.thornswoodClockHeld = false;
        this.loggingStartMoment = 0;
        this.authAttemptProgressIndicator = false;
        const reason = msgContent["reason"];
        const error = reason === 'update' ? strings.joinUpdate :
          reason === 'version-unavailable' ? strings.joinVersionUnavailable : strings.joinPassRefused;
        this.sp.storage[connectionDeniedStorageKey] = { error, at: Date.now() };
        this.controller.once("tick", () => this.controller.lookupListener(NetworkingService).close());
        break;
      }
      // case 'loginRequired':
      //   logTrace(this, 'loginRequired received');
      //   this.loginWithSkympIoCredentials();
      //   break;
      case 'loginFailedNotLoggedViaDiscord':
        this.authAttemptProgressIndicator = false;
        this.controller.lookupListener(NetworkingService).close();
        logTrace(this, 'loginFailedNotLoggedViaDiscord received');
        browserState.loginFailedReason = strings.loginViaDiscord;
        browserState.comment = '';
        this.setListenBrowserMessage(true, 'loginFailedNotLoggedViaDiscord received');
        this.loggingStartMoment = 0;
        this.sp.browser.executeJavaScript(new FunctionInfo(this.loginFailedWidgetSetter).getText({ events, browserState, authData: authData, strings }));
        break;
      case 'loginFailedNotInTheDiscordServer':
        this.authAttemptProgressIndicator = false;
        this.controller.lookupListener(NetworkingService).close();
        logTrace(this, 'loginFailedNotInTheDiscordServer received');
        browserState.loginFailedReason = strings.joinDiscordServer;
        browserState.comment = '';
        this.setListenBrowserMessage(true, 'loginFailedNotInTheDiscordServer received');
        this.loggingStartMoment = 0;
        this.sp.browser.executeJavaScript(new FunctionInfo(this.loginFailedWidgetSetter).getText({ events, browserState, authData: authData, strings }));
        break;
      case 'loginFailedBanned':
        this.authAttemptProgressIndicator = false;
        this.controller.lookupListener(NetworkingService).close();
        logTrace(this, 'loginFailedBanned received');
        browserState.loginFailedReason = strings.banned;
        browserState.comment = '';
        this.setListenBrowserMessage(true, 'loginFailedBanned received');
        this.loggingStartMoment = 0;
        this.sp.browser.executeJavaScript(new FunctionInfo(this.loginFailedWidgetSetter).getText({ events, browserState, authData: authData, strings }));
        break;
      case 'loginFailedIpMismatch':
        this.authAttemptProgressIndicator = false;
        this.controller.lookupListener(NetworkingService).close();
        logTrace(this, 'loginFailedIpMismatch received');
        browserState.loginFailedReason = strings.whatWasThat;
        browserState.comment = '';
        this.setListenBrowserMessage(true, 'loginFailedIpMismatch received');
        this.loggingStartMoment = 0;
        this.sp.browser.executeJavaScript(new FunctionInfo(this.loginFailedWidgetSetter).getText({ events, browserState, authData: authData, strings }));
        break;
    }
  }

  private onBrowserWindowLoadedAndOnlineAuthNeeded() {
    if (!this.isListenBrowserMessage) {
      logError(this, `isListenBrowserMessage was false for some reason, aborting auth`);
      return;
    }

    logTrace(this, `Showing widgets and starting loop`);

    authData = this.readAuthDataFromDisk();
    this.refreshWidgets();
    this.sp.browser.setVisible(true);
    this.sp.browser.setFocused(true);

    const timersService = this.controller.lookupListener(TimersService);

    logTrace(this, "Calling setTimeout for testing");
    try {
      timersService.setTimeout(() => {
        logTrace(this, "Test timeout fired");
      }, 1);
    } catch (e) {
      logError(this, "Failed to call setTimeout");
    }
  }

  private onBrowserMessage(e: BrowserMessageEvent) {
    if (e.arguments[0] === "thornswood" && e.arguments[1] === "preview") {
      if ((this.sp.settings["skymp5-client"]["gameData"] as any)?.chooseAtMenu && typeof CharacterSelectionPreview === "function") {
        this.preview ||= new CharacterSelectionPreview(this.sp,this.controller);
        this.preview.select(Number(e.arguments[2]));
      }
      return;
    }
    if (e.arguments[0] === "thornswood" && e.arguments[1] === "preview-close") {
      this.preview?.stop();
      return;
    }
    /*
      THORNSWOOD PATCH (Thornswood #8178): the menu's choice that comes
      before the wait for it. The page is up before the plugins run, and
      authNeeded comes on the client's first tick, so a pick could arrive
      before onAuthNeeded and was dropped here; Thornswood's front said it
      again every two seconds until the world loaded to cover that, and each
      repeat lowered the focus under whatever panel was open (#6713). The
      first pick before the wait is held now, and onAuthNeeded takes it. Only
      before authNeeded: after it, the wait below takes the pick, and a pick
      after a login is the front's (relogAs), never a second login here.
    */
    if (!this.authNeededSeen && e.arguments[0] === 'thornswood' && e.arguments[1] === 'select') {
      const chosen = Number(e.arguments[2]);
      if (Number.isInteger(chosen) && chosen > 0 && this.menuChoiceHeld === 0) {
        this.menuChoiceHeld = chosen;
        logTrace(this, `Menu choice held until the client needs it, profileId =`, chosen);
      }
      return;
    }
    if (!this.isListenBrowserMessage) {
      return;
    }

    const settingsService = this.controller.lookupListener(SettingsService);

    // THORNSWOOD PATCH (Thornswood #3941, #10741): a message is not logged
    // here, not even its kind. Every printConsole goes into
    // skyrim-platform.log, which goes up with the session's logs; the
    // message can be the words somebody else said near you (the chat page
    // hands the Thornswood front plugin every line that goes over a head),
    // and its kind alone was a line for every press on a page. A branch
    // below that needs a line logs what it reads itself.

    // THORNSWOOD PATCH: the menu's choice. Matched before the switch below so
    // the online widgets' default case never swallows it.
    if (this.menuChoiceWaiting && e.arguments[0] === 'thornswood' && e.arguments[1] === 'select') {
      const chosen = Number(e.arguments[2]);
      if (Number.isInteger(chosen) && chosen > 0) {
        this.menuChoiceWaiting = false;
        logTrace(this, `Menu choice received, profileId =`, chosen);
        const enter = () => this.controller.emitter.emit("authAttempt", { authGameData: { local: { profileId: chosen } } });
        if (this.preview) this.preview.stop(enter); else enter();
      } else {
        logTrace(this, `Menu choice ignored, not a profile id:`, JSON.stringify(e.arguments[2]));
      }
      return;
    }

    const eventKey = e.arguments[0];
    switch (eventKey) {
      case events.openDiscordOauth:
        browserState.comment = strings.openingBrowser;
        this.refreshWidgets();
        this.sp.win32.loadUrl(`${settingsService.getMasterUrl()}/api/users/login-discord?state=${this.discordAuthState}`);

        // Launch checkLoginState loop
        this.checkLoginState();
        break;
      case events.authAttempt:
        if (authData === null) {
          browserState.comment = strings.loginFirst;
          this.refreshWidgets();
          break;
        }

        this.writeAuthDataToDisk(authData);
        this.controller.emitter.emit("authAttempt", { authGameData: { remote: authData } });

        this.authAttemptProgressIndicator = true;

        break;
      case events.clearAuthData:
        // Doesn't seem to be used
        this.writeAuthDataToDisk(null);
        break;
      case events.openGithub:
        this.sp.win32.loadUrl(this.githubUrl);
        break;
      case events.openPatreon:
        this.sp.win32.loadUrl(this.patreonUrl);
        break;
      case events.updateRequired:
        this.sp.win32.loadUrl("https://skymp.net/UpdInstall");
        break;
      case events.backToLogin:
        this.sp.browser.executeJavaScript(new FunctionInfo(this.browsersideWidgetSetter).getText({ events, browserState, authData: authData, strings }));
        break;
      case events.joinDiscord:
        this.sp.win32.loadUrl("https://discord.gg/9KhSZ6zjGT");
        break;
      default:
        break;
    }
  }

  private createPlaySession(token: string, callback: (res: string, err: string) => void) {
    const settingsService = this.controller.lookupListener(SettingsService);
    const client = new this.sp.HttpClient(settingsService.getMasterUrl());

    const route = `/api/users/me/play/${settingsService.getServerMasterKey()}`;
    logTrace(this, `Creating play session ${route}`);

    client.post(route, {
      body: '{}',
      contentType: 'application/json',
      headers: {
        'authorization': token,
      },
      // @ts-ignore
    }, (res) => {
      if (res.status != 200) {
        callback('', 'status code ' + res.status);
      } else {
        // TODO: handle JSON.parse failure?
        callback(JSON.parse(res.body).session, '');
      }
    });
  }

  private checkLoginState() {
    if (!this.isListenBrowserMessage) {
      logTrace(this, `checkLoginState: isListenBrowserMessage was false, aborting check`);
      return;
    }

    const settingsService = this.controller.lookupListener(SettingsService);
    const timersService = this.controller.lookupListener(TimersService);

    // Social engineering protection, don't show the full state
    const halfDiscordAuthState = this.discordAuthState.slice(0, 16);

    logTrace(this, `Checking login state`, halfDiscordAuthState, '...');

    new this.sp.HttpClient(settingsService.getMasterUrl())
      .get("/api/users/login-discord/status?state=" + this.discordAuthState, undefined,
        // @ts-ignore
        (response) => {
          switch (response.status) {
            case 200:
              const {
                token,
                masterApiId,
                discordUsername,
                discordDiscriminator,
                discordAvatar,
              } = JSON.parse(response.body) as MasterApiAuthStatus;
              browserState.failCount = 0;
              this.createPlaySession(token, (playSession, error) => {
                if (error) {
                  browserState.failCount = 0;
                  browserState.comment = (error);
                  timersService.setTimeout(() => this.checkLoginState(), Math.floor((1.5 + Math.random() * 2) * 1000));
                  this.refreshWidgets();
                  return;
                }
                authData = {
                  session: playSession,
                  masterApiId,
                  discordUsername,
                  discordDiscriminator,
                  discordAvatar,
                };
                browserState.comment = strings.linkedSuccessfully;
                this.refreshWidgets();
              });
              break;
            case 401: // Unauthorized
              browserState.failCount = 0;
              browserState.comment = '';//(`Still waiting...`);
              timersService.setTimeout(() => this.checkLoginState(), Math.floor((1.5 + Math.random() * 2) * 1000));
              break;
            case 403: // Forbidden
            case 404: // Not found
              browserState.failCount = 9000;
              browserState.comment = (`Fail: ${response.body}`);
              break;
            default:
              ++browserState.failCount;
              browserState.comment = `Server returned ${response.status.toString() || "???"} "${response.body || response.error}"`;
              timersService.setTimeout(() => this.checkLoginState(), Math.floor((1.5 + Math.random() * 2) * 1000));
          }
        });
  };

  private refreshWidgets() {
    this.sp.browser.executeJavaScript(new FunctionInfo(this.browsersideWidgetSetter).getText({ events, browserState, authData: authData, strings }));
    this.authDialogOpen = true;
  };

  public readAuthDataFromDisk(): RemoteAuthGameData | null {
    logTrace(this, `Reading`, this.pluginAuthDataName, `from disk`);

    try {
      // @ts-expect-error (TODO: Remove in 2.10.0)
      const data = this.sp.getPluginSourceCode(this.pluginAuthDataName, "PluginsNoLoad");

      if (!data) {
        logTrace(this, `Read empty`, this.pluginAuthDataName, `returning null`);
        return null;
      }

      return JSON.parse(data.slice(2)) || null;
    } catch (e) {
      logError(this, `Error reading`, this.pluginAuthDataName, `from disk:`, e, `, falling back to null`);
      return null;
    }
  }

  private writeAuthDataToDisk(data: RemoteAuthGameData | null) {
    const content = "//" + (data ? JSON.stringify(data) : "null");

    logTrace(this, `Writing`, this.pluginAuthDataName, `to disk:`, content);

    try {
      this.sp.writePlugin(
        this.pluginAuthDataName,
        content,
        // @ts-expect-error (TODO: Remove in 2.10.0)
        "PluginsNoLoad"
      );
    } catch (e) {
      logError(this, `Error writing`, this.pluginAuthDataName, `to disk:`, e, `, will not remember user`);
    }
  };

  private deniedWidgetSetter = () => {
    const widget = {
      type: "form",
      id: 2,
      caption: strings.updateCaption,
      elements: [
        {
          type: "text",
          text: strings.updateAvailable,
          tags: []
        },
        {
          type: "text",
          text: strings.downloadAt,
          tags: []
        },
        {
          type: "text",
          text: "skymp.net",
          tags: []
        },
        {
          type: "button",
          text: strings.openSkympNet,
          tags: ["ELEMENT_STYLE_MARGIN_EXTENDED"],
          click: () => window.skyrimPlatform.sendMessage(events.updateRequired),
          hint: strings.updateDownloadHint,
        }
      ]
    }
    window.skyrimPlatform.widgets.set([widget]);

    // Make sure gamemode will not be able to update widgets anymore
    window.skyrimPlatform.widgets = null;
  }

  private loginFailedWidgetSetter = () => {
    const splitParts = browserState.loginFailedReason.split('\n');

    const textElements = splitParts.map((part) => ({
      type: "text",
      text: part,
      tags: [],
    }));

    const widget = {
      type: "form",
      id: 2,
      caption: strings.oops,
      elements: new Array<any>()
    }

    textElements.forEach((element) => widget.elements.push(element));

    if (browserState.loginFailedReason === strings.joinDiscordServer) {
      widget.elements.push({
        type: "button",
        text: strings.join,
        tags: ["ELEMENT_STYLE_MARGIN_EXTENDED"],
        click: () => window.skyrimPlatform.sendMessage(events.joinDiscord),
        hint: null
      });
    }

    widget.elements.push({
      type: "button",
      text: strings.back,
      tags: ["ELEMENT_STYLE_MARGIN_EXTENDED"],
      click: () => window.skyrimPlatform.sendMessage(events.backToLogin),
      hint: undefined
    });

    window.skyrimPlatform.widgets.set([widget]);
  }

  private browsersideWidgetSetter = () => {
    const loginWidget = {
      type: "form",
      id: 1,
      caption: strings.authorization,
      elements: [
        // {
        //   type: "button",
        //   tags: ["BUTTON_STYLE_GITHUB"],
        //   hint: "get a colored nickname and mention in news",
        //   click: () => window.skyrimPlatform.sendMessage(events.openGithub),
        // },
        // {
        //   type: "button",
        //   tags: ["BUTTON_STYLE_PATREON", "ELEMENT_SAME_LINE", "HINT_STYLE_RIGHT"],
        //   hint: "get a colored nickname and other bonuses for patrons",
        //   click: () => window.skyrimPlatform.sendMessage(events.openPatreon),
        // },
        // {
        //   type: "icon",
        //   text: "username",
        //   tags: ["ICON_STYLE_SKYMP"],
        // },
        // {
        //   type: "icon",
        //   text: "",
        //   tags: ["ICON_STYLE_DISCORD"],
        // },
        {
          type: "text",
          text: (
            authData ? (
              authData.discordUsername
                ? `${authData.discordUsername}`
                : `id: ${authData.masterApiId}`
            ) : strings.notAuthorized
          ),
          tags: [/*"ELEMENT_SAME_LINE", "ELEMENT_STYLE_MARGIN_EXTENDED"*/],
        },
        // {
        //   type: "icon",
        //   text: "discord",
        //   tags: ["ICON_STYLE_DISCORD"],
        // },
        {
          type: "button",
          text: authData ? strings.changeAccount : strings.loginViaSkymp,
          tags: [/*"ELEMENT_SAME_LINE"*/],
          click: () => window.skyrimPlatform.sendMessage(events.openDiscordOauth),
          hint: strings.loginOrChangeHint,
        },
        {
          type: "button",
          text: strings.play,
          tags: ["BUTTON_STYLE_FRAME", "ELEMENT_STYLE_MARGIN_EXTENDED"],
          click: () => window.skyrimPlatform.sendMessage(events.authAttempt),
          hint: strings.connectToServer,
        },
        {
          type: "text",
          text: browserState.comment,
          tags: [],
        },
      ]
    };
    window.skyrimPlatform.widgets.set([loginWidget]);
  };

  private handleConnectionDenied(e: ConnectionDenied) {
    this.authAttemptProgressIndicator = false;

    if (e.error.toLowerCase().includes("invalid password")) {
      this.controller.once("tick", () => {
        this.controller.lookupListener(NetworkingService).close();
      });
      this.sp.browser.executeJavaScript(new FunctionInfo(this.deniedWidgetSetter).getText({ events, strings }));
      this.sp.browser.setVisible(true);
      this.sp.browser.setFocused(true);
      this.controller.once("update", () => {
        this.sp.Game.disablePlayerControls(true, true, true, true, true, true, true, true, 0);
      });
      this.setListenBrowserMessage(true, 'connectionDenied event received');
    }
  }

  private handleConnectionAccepted() {
    this.setListenBrowserMessage(false, 'connectionAccepted event received');
    // THORNSWOOD PATCH (Thornswood #1320): a challenge was for the last connection.
    this.thornswoodChallenge = null;
    this.thornswoodClockHeld = false;
    this.loggingStartMoment = Date.now();

    const authData = this.sp.storage[authGameDataStorageKey] as AuthGameData | undefined;
    if (authData?.local) {
      logTrace(this,
        `Logging in offline mode, profileId =`, authData.local.profileId
      );
      const message: CustomPacketMessage = {
        t: MsgType.CustomPacket,
        contentJsonDump: JSON.stringify({
          customPacketType: 'loginWithSkympIo',
          gameData: {
            profileId: authData.local.profileId,
          },
        }),
      };
      this.controller.emitter.emit("sendMessage", {
        message: message,
        reliability: "reliable"
      });
      return;
    }

    if (authData?.remote) {
      logTrace(this, 'Logging in as a master API user');
      const message: CustomPacketMessage = {
        t: MsgType.CustomPacket,
        contentJsonDump: JSON.stringify({
          customPacketType: 'loginWithSkympIo',
          gameData: {
            session: authData.remote.session,
          },
        }),
      };
      this.controller.emitter.emit("sendMessage", {
        message: message,
        reliability: "reliable"
      });
      return;
    }

    logError(this, 'Not found authentication method');
  };

  private onTick() {
    if (this.thornswoodChallenge !== null) {
      this.answerThornswoodChallenge();
    }
    // TODO: Should be no hardcoded/magic-number limit
    // TODO: Busy waiting is bad. Should be replaced with some kind of event
    const maxLoggingDelay = 15000;
    if (this.loggingStartMoment && Date.now() - this.loggingStartMoment > maxLoggingDelay) {
      logTrace(this, 'Max logging delay reached received');

      if (this.playerEverSawActualGameplay) {
        logTrace(this, 'Player saw actual gameplay, reconnecting');
        this.loggingStartMoment = 0;
        this.controller.lookupListener(NetworkingService).reconnect();
        // TODO: should we prompt user to relogin?
      } else {
        logTrace(this, 'Player never saw actual gameplay, showing login dialog');
        this.loggingStartMoment = 0;
        this.authAttemptProgressIndicator = false;
        this.controller.lookupListener(NetworkingService).close();
        browserState.comment = "";
        browserState.loginFailedReason = strings.technicalIssues;
        this.sp.browser.executeJavaScript(new FunctionInfo(this.loginFailedWidgetSetter).getText({ events, browserState, authData: authData, strings }));

        authData = null;
        this.writeAuthDataToDisk(null);
      }
    }

    if (this.authAttemptProgressIndicator) {
      this.authAttemptProgressIndicatorCounter++;

      if (this.authAttemptProgressIndicatorCounter === 1000000) {
        this.authAttemptProgressIndicatorCounter = 0;
      }

      const slowCounter = Math.floor(this.authAttemptProgressIndicatorCounter / 15);

      const dot = slowCounter % 3 === 0 ? '.' : slowCounter % 3 === 1 ? '..' : '...';

      browserState.comment = strings.connecting + dot;
      this.refreshWidgets();
    }
  }

  private onceUpdate() {
    this.playerEverSawActualGameplay = true;
  }

  private isListenBrowserMessage() {
    return this._isListenBrowserMessage;
  }

  private setListenBrowserMessage(value: boolean, reason: string) {
    logTrace(this, `setListenBrowserMessage:`, value, `reason:`, reason);
    this._isListenBrowserMessage = value;
  }

  private _isListenBrowserMessage = false;

  /*
    THORNSWOOD PATCH (Thornswood #1320). The answer to the server's challenge:
    the join pass and its mac over this connection's nonce, once. The pass
    comes from the launcher through the front plugin, and the launcher asks
    the site for it when the character is picked, at the same moment this
    connects, so the challenge can land first: then it waits for the pass to
    be in storage, read on each tick, and goes the tick it is there.
  */
  private answerThornswoodChallenge() {
    const nonce = this.thornswoodChallenge;
    if (nonce === null) {
      return;
    }
    const jp = readThornswoodJoinPass(this.sp.storage[thornswoodJoinPassStorageKey]);
    if (!jp) {
      if (!this.thornswoodChallengeWaitSaid) {
        this.thornswoodChallengeWaitSaid = true;
        logTrace(this, 'thornswoodLoginChallenge: no join pass in storage yet, answering when there is one');
      }
      // Thornswood #10495: onTick's clock is for the server's answer, and
      // until the pass is here the server is waiting on this game, not the
      // other way round. It is held, and starts again when the proof goes.
      // A clock already stopped (the character came) stays stopped.
      if (this.loggingStartMoment) {
        this.loggingStartMoment = 0;
        this.thornswoodClockHeld = true;
      }
      return;
    }
    this.thornswoodChallenge = null;
    if (this.thornswoodClockHeld) {
      this.thornswoodClockHeld = false;
      this.loggingStartMoment = Date.now();
    }
    const message: CustomPacketMessage = {
      t: MsgType.CustomPacket,
      contentJsonDump: JSON.stringify({
        customPacketType: 'thornswoodLoginProof',
        pass: jp.pass,
        mac: thornswoodLoginMac(jp.key, nonce),
      }),
    };
    this.controller.emitter.emit("sendMessage", {
      message: message,
      reliability: "reliable"
    });
    logTrace(this, 'thornswoodLoginChallenge answered');
  }

  private thornswoodChallenge: string | null = null;
  // Thornswood #10495: true while the login clock waits on this game's own
  // join pass (see answerThornswoodChallenge).
  private thornswoodClockHeld = false;
  private thornswoodChallengeWaitSaid = false;

  // THORNSWOOD PATCH: see onAuthNeeded. True while the menu's choice is
  // awaited.
  private menuChoiceWaiting = false;
  // Thornswood #8178: a pick made before authNeeded, taken when it comes.
  private menuChoiceHeld = 0;
  private authNeededSeen = false;

  private trigger = {
    authNeededFired: false,
    browserWindowLoadedFired: false,

    get conditionMet() {
      return this.authNeededFired && this.browserWindowLoadedFired
    }
  };
  private discordAuthState = crypto.randomBytes(32).toString('hex');
  private authDialogOpen = false;

  private loggingStartMoment = 0;

  private authAttemptProgressIndicator = false;
  private authAttemptProgressIndicatorCounter = 0;

  private playerEverSawActualGameplay = false;

  private readonly githubUrl = "https://github.com/skyrim-multiplayer/skymp";
  private readonly patreonUrl = "https://www.patreon.com/skymp";
  private readonly pluginAuthDataName = `auth-data-no-load`;
}
