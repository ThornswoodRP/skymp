import { Mod, ServerMods } from "../messages_http/serverManifest";

export type ScreenNotice = {
  text: string;
  color: [number, number, number, number];
  clearDelay?: number;
};

// When getServerMods could not fetch a list after retries. Not a mismatch:
// the server never answered, so the check did not run.
export function noticeServerModsUnreachable(): ScreenNotice {
  return {
    text:
      "The server did not answer.\nLoad order could not be checked.\nCheck console for details.",
    color: [255, 255, 0, 1],
    clearDelay: 5,
  };
}

export function noticeLoadOrderUnavailable(): ScreenNotice {
  return {
    text: "Load order could not be checked completely.\nCheck console for details.",
    color: [255, 255, 0, 1],
    clearDelay: 5,
  };
}

// Exactly the Steam-owned files the launcher Verify.cs and the game front
// check by name/order only. Steam can supply different official revisions.
const storefront = new Set([
  'skyrim.esm', 'update.esm', 'dawnguard.esm', 'hearthfires.esm', 'dragonborn.esm',
  'ccbgssse001-fish.esm', 'ccbgssse025-advdsgs.esm', 'ccbgssse037-curios.esl',
  'ccqdrsse001-survivalmode.esl', '_resourcepack.esl',
]);

export function isStorefrontPlugin(filename: string): boolean {
  return storefront.has(filename.toLowerCase());
}

export function validPluginList(mods: unknown): mods is Mod[] {
  return Array.isArray(mods) && mods.every(mod => mod && typeof mod.filename === 'string' &&
    mod.filename.length > 0);
}

// A crc32 is a signed 32 bit number on both sides: crc-32 in manifestGen.ts
// returns one, and getFileInfo (FileInfoApi.cpp) casts to one to match it. So
// about half of all plugins have one below zero (Thornswood #10163).
function measured(mod: Mod): boolean {
  return Number.isFinite(mod.size) && mod.size > 0 && Number.isInteger(mod.crc32) &&
    mod.crc32 === (mod.crc32 | 0);
}

export function noticeTooManyClientMods(): ScreenNotice {
  return {
    text:
      "LOAD ORDER WARNING: you have more mods than server!\nCheck console for details.",
    color: [255, 255, 0, 1],
    clearDelay: 5,
  };
}

export function noticeLoadOrderMismatch(ignoreMismatch: boolean): ScreenNotice {
  if (ignoreMismatch) {
    return {
      text:
        "LOAD ORDER ERROR!\nHowever, ignoring it because of ignoreLoadOrderMismatch being set." +
        "\nExpect EVERYTHING BREAK, unless you know what you are doing.\nCheck console for details." +
        "\nThis message will disappear after 30 seconds.",
      color: [255, 0, 0, 1],
      clearDelay: 30,
    };
  }
  return {
    text: "LOAD ORDER ERROR!\nCheck console for details.",
    color: [255, 0, 0, 1],
  };
}

// Which of the game's two plugin lists a result is about. The game numbers
// full plugins (Game.getModName) and light plugins (Game.getLightModName)
// apart, and a form names its plugin by its place in one of them, so each
// list is compared with the server's position by position on its own
// (Thornswood #1715).
export type PluginList = "full" | "light";

export type LoadOrderEval =
  | { kind: "unreachable" }
  | { kind: "unavailable" }
  | { kind: "ok" }
  | { kind: "tooManyClientMods"; list: PluginList }
  | {
      kind: "tooFewClientMods";
      list: PluginList;
      serverCount: number;
      clientCount: number;
    }
  | { kind: "mismatch"; list: PluginList; indices: number[] }
  | { kind: "unmeasured"; list: PluginList; indices: number[] };

export interface ClientMods {
  mods: Mod[];
  light: Mod[];
}

function evaluateList(
  list: PluginList,
  clientMods: Mod[],
  serverMods: Mod[],
): LoadOrderEval {
  if (clientMods.length < serverMods.length) {
    return {
      kind: "tooFewClientMods",
      list,
      serverCount: serverMods.length,
      clientCount: clientMods.length,
    };
  }
  if (clientMods.length > serverMods.length) {
    return { kind: "tooManyClientMods", list };
  }
  const indices: number[] = [];
  const unmeasured: number[] = [];
  for (let i = 0; i < serverMods.length; ++i) {
    const client = clientMods[i], server = serverMods[i];
    if (client.filename.toLowerCase() !== server.filename.toLowerCase()) {
      indices.push(i);
      continue;
    }
    if (isStorefrontPlugin(server.filename)) continue;
    if (!measured(client) || !measured(server)) {
      unmeasured.push(i);
      continue;
    }
    if (client.size !== server.size || client.crc32 !== server.crc32) indices.push(i);
  }
  if (indices.length !== 0) return { kind: "mismatch", list, indices };
  if (unmeasured.length !== 0) return { kind: "unmeasured", list, indices: unmeasured };
  return { kind: "ok" };
}

// The full lists first, then the light ones. A server whose manifest has no
// light list was built before the server loaded light plugins and has none
// to compare with.
export function evaluateLoadOrder(
  clientMods: ClientMods,
  serverMods: ServerMods | null,
): LoadOrderEval {
  if (serverMods === null) {
    return { kind: "unreachable" };
  }
  if (!validPluginList(clientMods.mods) || !validPluginList(serverMods.mods) ||
      !validPluginList(clientMods.light) || (serverMods.light !== undefined && !validPluginList(serverMods.light))) {
    return { kind: "unavailable" };
  }
  const full = evaluateList("full", clientMods.mods, serverMods.mods);
  if ((full.kind !== "ok" && full.kind !== "unmeasured") || serverMods.light === undefined) return full;
  const light = evaluateList("light", clientMods.light, serverMods.light);
  // A missing file measurement cannot conceal definite mismatched light order.
  return light.kind === "ok" || (light.kind === "unmeasured" && full.kind === "unmeasured") ? full : light;
}

// Screen text for a completed evaluation. Null when nothing should be shown.
export function screenNoticeForEval(
  result: LoadOrderEval,
  ignoreMismatch: boolean,
): ScreenNotice | null {
  switch (result.kind) {
    case "unreachable":
      return noticeServerModsUnreachable();
    case "unavailable":
    case "unmeasured":
      return noticeLoadOrderUnavailable();
    case "tooManyClientMods":
      return noticeTooManyClientMods();
    case "tooFewClientMods":
    case "mismatch":
      return noticeLoadOrderMismatch(ignoreMismatch);
    case "ok":
      return null;
  }
}
