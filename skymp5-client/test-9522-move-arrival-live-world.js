// test-9522-move-arrival-live-world.js
//
//     node skymp5-client/test-9522-move-arrival-live-world.js
//
// Thornswood #9522. Alone in a dungeon on Main, opening a menu paused the
// game as it does offline. The tester's skyrim-platform.log (17 Dec, Main
// 1.3.218) said why: after the main menu opened at the start of the session
// the menu owner reported "live 0" for the whole session, and "pauses 1"
// whenever a menu was up. The live world is ended by the main menu
// (GameplayMenuUnpaused's Title) and was begun again only by a finished
// save load (kNewGame or kPostLoadGame). Thornswood brings a character back
// from the main menu by moving it there with moveRefrToPosition and loads no
// save ("saves: 10 save(s), 0 from loadGame" in the same log), so nothing
// began it again.
//
// What it checks, by reading the sources:
//   1. skyrim-platform gives mpClientPlugin a worldEntered that does what a
//      finished load does for the menus (GameplayMenuUnpaused::WorldLoaded(true));
//   2. its type is declared for the client;
//   3. remoteServer.ts calls it when the character it moved has arrived,
//      before the outfit settles, and nowhere else.
//
// SERVICE=<file> reads another copy of remoteServer.ts; against the one
// before the change, 3 fails.
'use strict';

const fs = require('fs');
const path = require('path');

const ROOT = path.join(__dirname, '..');
const read = (...p) => fs.readFileSync(path.join(ROOT, ...p), 'utf8').replace(/\r/g, '');

let failed = 0;
function check(what, ok) {
  console.log((ok ? 'PASS  ' : 'FAIL  ') + what);
  if (!ok) failed++;
}

const api = read('skyrim-platform', 'src', 'platform_se', 'skyrim_platform', 'MpClientPluginApi.cpp');
const header = read('skyrim-platform', 'src', 'platform_se', 'skyrim_platform', 'MpClientPluginApi.h');
const types = read('skyrim-platform', 'src', 'platform_se', 'codegen', 'convert-files', 'skyrimPlatform.ts');
// The definitions the client's build compiles against, kept beside it by hand.
const definitions = read('skyrim-platform', 'src', 'platform_se', 'codegen', 'convert-files', 'Definitions.txt');
const service = process.env.SERVICE
  ? fs.readFileSync(process.env.SERVICE, 'utf8').replace(/\r/g, '')
  : read('skymp5-client', 'src', 'services', 'services', 'remoteServer.ts');

// 1
const body = /Napi::Value MpClientPluginApi::WorldEntered\(const Napi::CallbackInfo& info\)\s*\{([\s\S]*?)\n\}/.exec(api);
check('worldEntered is defined', !!body);
check('and begins the live world as a finished load does',
  !!body && /GameplayMenuUnpaused::WorldLoaded\(true\);/.test(body[1]) && !/RequestClient|WorldLoading/.test(body[1]));
check('it is registered on mpClientPlugin as worldEntered',
  /"worldEntered",\s*Napi::Function::New\(env, NapiHelper::WrapCppExceptions\(WorldEntered\)\)/.test(header));

// 2
const typed = (text) => /interface MpClientPlugin \{[\s\S]*?\n  worldEntered\(\): void\n[\s\S]*?\}/.test(text);
check('the client has its type', typed(types));
check('and so do the definitions the platform is built from', typed(definitions));
// The client compiles against the published platform types, so a call the
// fork adds is declared where the client declares the fork's others.
const listener = read('skymp5-client', 'src', 'services', 'services', 'clientListener.ts');
check('and the client declares it beside the fork\'s other calls',
  /declare module "skyrimPlatform" \{[\s\S]*?interface MpClientPlugin \{\s*worldEntered\(\): void;\s*\}/.test(listener));

// 3
const calls = service.split('mpClientPlugin.worldEntered()').length - 1;
check('the client says it exactly once', calls === 1);
const arrival = /for \(let attempt = 0; attempt < 120 && ownerIsCurrent\(\); attempt\+\+\) \{\s*TESModPlatform\.moveRefrToPosition\([\s\S]*?if \(ownerIsLoaded\(\)\) \{([\s\S]*?)\n\s*\}\n\s*\}/.exec(service);
check('the move path is found', !!arrival);
const inside = arrival ? arrival[1].replace(/\/\/.*$/gm, '') : '';
check('the moved character\'s arrival says the world is entered, then the outfit settles',
  /this\.sp\.mpClientPlugin\.worldEntered\(\);\s*await settleOwner\(\);\s*return;/.test(inside));

console.log(failed ? failed + ' failed' : 'all passed');
process.exitCode = failed ? 1 : 0;
