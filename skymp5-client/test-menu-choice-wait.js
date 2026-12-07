// test-menu-choice-wait.js
//
//     node skymp5-client/test-menu-choice-wait.js
//
// Thornswood #7687. With gameData.chooseAtMenu the client waits at the main
// menu for the character choice page's pick ('thornswood', 'select', id).
// It used to log in as gameData.profileId, the last character played, after
// three minutes with no pick (unless the page had said 'stay'). The server
// lets in only a profile with a join pass, and the launcher fetches one only
// for a character picked at the menu, so that login never had one: on main
// on 27 Nov a game left at the menu logged in by itself at three minutes and
// was dropped 180 s later. Now it logs in only as the profile picked.
//
// WHAT THIS RUNS. The real authService.ts, its TypeScript types taken off
// (node's module.stripTypeScriptTypes, Node 22.13 or newer, or the
// typescript package), every import a stub, over a stand-in controller that
// records every authAttempt and a clock this file moves.
//
// What it checks:
//   1. with chooseAtMenu, ten minutes at the menu with no pick logs nobody in;
//   2. the old page's 'stay' and 'choosing' change nothing and throw nothing;
//   3. the pick logs in as the profile picked, once;
//   4. a second pick after that is not taken;
//   5. a pick that is not a profile id is not taken, and the wait goes on;
//   6. without chooseAtMenu the settings' profileId logs in at once, as before;
//   7. a pick made before authNeeded is held and taken when it comes, once
//      (Thornswood #8178), and a pick after a login is never a second login;
//   8. only a profile id is held.
//
// AUTH=<file> runs it against another copy; against the code before #7687
// case 1 fails, and against the code before #8178 case 7 fails.
'use strict';

const fs = require('fs');
const path = require('path');

const ROOT = __dirname;
const AUTH = process.env.AUTH ||
  path.join(ROOT, 'src', 'services', 'services', 'authService.ts');

let pass = 0;
let fail = 0;
function yes(what, cond) {
  if (cond) { pass++; console.log('PASS  ' + what); }
  else { fail++; console.log('FAIL  ' + what); }
}

function stripTypes(src) {
  const mod = require('module');
  if (typeof mod.stripTypeScriptTypes === 'function') {
    const warn = process.emitWarning;
    process.emitWarning = function () { };
    try { return mod.stripTypeScriptTypes(src, { mode: 'transform' }); }
    finally { process.emitWarning = warn; }
  }
  let ts = null;
  try { ts = require('typescript'); } catch (e) { ts = null; }
  if (ts && typeof ts.transpileModule === 'function') {
    return ts.transpileModule(src, {
      compilerOptions: { target: ts.ScriptTarget.ES2019, module: ts.ModuleKind.ESNext },
    }).outputText;
  }
  throw new Error('needs Node 22.13 or newer, or the typescript package (yarn install here)');
}

// The loader of test-browser-at-menu.js, with "import * as" as well: every
// import comes from stubs.
function load(file, stubs) {
  let js = stripTypes(fs.readFileSync(file, 'utf8').split('\r').join(''));
  js = js.replace(/^import\s+\*\s+as\s+(\w+)\s+from\s+["']([^"']+)["'];?/gm, function (m, name, from) {
    return 'const ' + name + ' = __stub(' + JSON.stringify(from) + ');';
  });
  js = js.replace(/^import\s+\{([^}]*)\}\s+from\s+["']([^"']+)["'];?/gm, function (m, names, from) {
    const list = names.split(',').map(function (n) { return n.trim(); }).filter(Boolean)
      .map(function (n) { return n.replace(/^type\s+/, '').replace(/\s+as\s+/, ': '); });
    return 'const { ' + list.join(', ') + ' } = __stub(' + JSON.stringify(from) + ');';
  });
  const exported = [];
  js = js.replace(/^export\s+(class|const|let|function)\s+(\w+)/gm, function (m, kind, name) {
    exported.push(name);
    return kind + ' ' + name;
  });
  js += '\nreturn { ' + exported.join(', ') + ' };';
  return new Function('__stub', js)(function (from) { return stubs[from] || {}; });
}

class ClientListener { }
class FunctionInfo { constructor() { } getText() { return ''; } }
const stubs = {
  'crypto': { randomBytes: function () { return { toString: function () { return 'state'; } }; } },
  'fs': { readFileSync: function () { throw new Error('no locale here'); } },
  '../../logging': { logTrace: function () { }, logError: function () { } },
  '../../lib/functionInfo': { FunctionInfo: FunctionInfo },
  './clientListener': { ClientListener: ClientListener },
  'skyrimPlatform': { browser: { executeJavaScript: function () { } }, Menu: {} },
  '../../features/authModel': { authGameDataStorageKey: 'authGameData' },
  '../../features/thornswoodLoginProof': {},
};
const AuthService = load(AUTH, stubs).AuthService;

// A client at the main menu. settings is what sp.settings holds.
let clock = 1000000;
const realNow = Date.now;
Date.now = function () { return clock; };

function rig(settings) {
  const w = { attempts: [], threw: null };
  const own = {};
  const emitted = {};
  const sp = {
    settings: settings,
    browser: { executeJavaScript: function () { }, setFocused: function () { }, setVisible: function () { } },
    storage: {},
    win32: { loadUrl: function () { } },
  };
  const controller = {
    on: function (ev, fn) { (own[ev] = own[ev] || []).push(fn); },
    once: function (ev, fn) { (own[ev] = own[ev] || []).push(fn); },
    emitter: {
      on: function (ev, fn) { (emitted[ev] = emitted[ev] || []).push(fn); },
      emit: function (ev, e) { if (ev === 'authAttempt') { w.attempts.push(e); } },
    },
    lookupListener: function () { return { getMasterUrl: function () { return ''; }, getServerMasterKey: function () { return ''; } }; },
  };
  try { w.service = new AuthService(sp, controller); } catch (e) { w.threw = e; }
  w.fire = function (ev, e) {
    try { (emitted[ev] || []).forEach(function (f) { f(e || {}); }); } catch (x) { w.threw = x; }
  };
  w.tick = function () {
    try { (own.tick || []).forEach(function (f) { f(); }); } catch (x) { w.threw = x; }
  };
  w.say = function () {
    const args = Array.prototype.slice.call(arguments);
    try { (own.browserMessage || []).forEach(function (f) { f({ arguments: args }); }); } catch (x) { w.threw = x; }
  };
  return w;
}

// 1. Ten minutes at the menu, ticking, and nobody picks.
const a = rig({ 'skymp5-client': { gameData: { chooseAtMenu: true, profileId: 7 } } });
yes('the client loads with chooseAtMenu', a.threw === null && !!a.service);
a.fire('authNeeded');
for (let s = 0; s < 600; s++) { clock += 1000; a.tick(); }
yes('ten minutes at the menu with no pick logs nobody in', a.attempts.length === 0);
yes('and nothing threw', a.threw === null);

// 2. The page and the front from before this change still say these.
a.say('thornswood', 'choosing');
a.say('thornswood', 'stay');
for (let s = 0; s < 300; s++) { clock += 1000; a.tick(); }
yes("'stay' and 'choosing' log nobody in", a.attempts.length === 0);
yes('and throw nothing', a.threw === null);

// 5. Not a profile id.
a.say('thornswood', 'select', 'nobody');
a.say('thornswood', 'select', 0);
yes('a pick that is not a profile id is not taken', a.attempts.length === 0);

// 3. The pick.
a.say('thornswood', 'select', 9);
yes('the pick logs in once', a.attempts.length === 1);
yes('as the profile picked, not the last one played',
  a.attempts.length === 1 && a.attempts[0].authGameData.local.profileId === 9);

// 4. Once taken, the wait is over.
a.say('thornswood', 'select', 11);
for (let s = 0; s < 300; s++) { clock += 1000; a.tick(); }
yes('a second pick after that is not taken', a.attempts.length === 1);

// 6. No choice at the menu: the settings' profile, at once, as before.
const b = rig({ 'skymp5-client': { gameData: { profileId: 7 } } });
b.fire('authNeeded');
yes('without chooseAtMenu the settings\' profileId logs in at once',
  b.attempts.length === 1 && b.attempts[0].authGameData.local.profileId === 7);

// 7. Thornswood #8178: the pick comes before the client's authNeeded.
const c = rig({ 'skymp5-client': { gameData: { chooseAtMenu: true, profileId: 7 } } });
c.say('thornswood', 'select', 21);
c.say('thornswood', 'select', 22);
yes('a pick before authNeeded logs nobody in yet', c.attempts.length === 0 && c.threw === null);
c.fire('authNeeded');
yes('authNeeded takes the pick made before it, once, with nothing said again',
  c.attempts.length === 1 && c.attempts[0].authGameData.local.profileId === 21);
c.say('thornswood', 'select', 21);
c.say('thornswood', 'select', 23);
for (let s = 0; s < 60; s++) { clock += 1000; c.tick(); }
yes('a pick after that is not a second login', c.attempts.length === 1 && c.threw === null);

// 8. A pick that is not a profile id before authNeeded is not held.
const d = rig({ 'skymp5-client': { gameData: { chooseAtMenu: true, profileId: 7 } } });
d.say('thornswood', 'select', 'nobody');
d.say('thornswood', 'select', 0);
d.fire('authNeeded');
yes('a held pick must be a profile id: the wait goes on', d.attempts.length === 0);
d.say('thornswood', 'select', 31);
yes('and the pick after the wait began is taken', d.attempts.length === 1 && d.attempts[0].authGameData.local.profileId === 31);

Date.now = realNow;
console.log(pass + ' passed, ' + fail + ' failed');
process.exit(fail ? 1 : 0);
