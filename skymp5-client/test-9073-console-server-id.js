// test-9073-console-server-id.js
//
//     node skymp5-client/test-9073-console-server-id.js
//
// Thornswood #9073 (upstream SkyMP 1606). The console names the reference you
// click by the id this game gave it. A reference the server made (0xff...)
// has another id on the server, and so does your own character (0x14 here),
// and the server's id is the one its commands and logs use. Staff read the id
// off the console, so it named the wrong thing.
//
// WHAT THIS RUNS. The real services/services/consoleCommandsService.ts, its
// TypeScript types taken off (node's module.stripTypeScriptTypes, Node 22.13
// or newer, or the typescript package), over a stand-in Skyrim Platform: the
// console's open state, its selected reference (Game.getCurrentConsoleRef),
// printConsole, and the id translation of view/worldViewMisc.ts.
//
// What it checks:
//   1. clicking a reference the server made says its server id, once;
//   2. clicking your own character says your character's server id;
//   3. a reference from a plugin, whose id is the same on both, says nothing;
//   4. clicking the same reference again says nothing more, and the next one
//      is said;
//   5. closed and opened again, the console says the selection again;
//   6. with the console closed nothing is asked of the game.
//
// SERVICE=<file> runs it against another copy; against the service before the
// change, 1, 2, both parts of 4 and 5 fail.
'use strict';

const fs = require('fs');
const path = require('path');

const SERVICE = process.env.SERVICE ||
  path.join(__dirname, 'src', 'services', 'services', 'consoleCommandsService.ts');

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

// The loader of test-stagger-relay.js.
function load(file, stubs) {
  let js = stripTypes(fs.readFileSync(file, 'utf8').split('\r').join(''));
  js = js.replace(/^import\s+\{([^}]*)\}\s+from\s+["']([^"']+)["'];?/gm, function (m, names, from) {
    const list = names.split(',').map(function (n) { return n.trim(); }).filter(Boolean)
      .map(function (n) { return n.replace(/^type\s+/, '').replace(/\s+as\s+/, ': '); })
      .filter(function (n) { return !/^\/\//.test(n); });
    return 'const { ' + list.join(', ') + ' } = __stub(' + JSON.stringify(from) + ');';
  });
  const exported = [];
  js = js.replace(/^export\s+(class|const|let|var|function|enum)\s+(\w+)/gm, function (m, kind, name) {
    exported.push(name);
    return kind + ' ' + name;
  });
  js += '\nreturn { ' + exported.join(', ') + ' };';
  return new Function('__stub', js)(function (from) { return stubs[from] || {}; });
}

// The game: the console, its selection, and what it printed.
let consoleOpen = false;
let selected = null;
let asked = 0;
const printed = [];
function refr(id) { return { getFormID: function () { return id; } }; }

// view/worldViewMisc.ts localIdToRemoteId over a world with two server
// references and your character, whose server id is 0xff000a01.
const REMOTE = { 0xff000d12: 0xff00a1b3, 0xff000d13: 0x1ff00a1b4 };
const MY_SERVER_ID = 0xff000a01;
function localIdToRemoteId(localId, newCast) {
  if (newCast && localId === 0x14) return MY_SERVER_ID;
  if (localId >= 0xff000000) return REMOTE[localId] || 0;
  return localId;
}

const sp = {
  findConsoleCommand: function () { return { shortName: '', execute: null }; },
  printConsole: function (s) { printed.push(String(s)); },
  Ui: { isMenuOpen: function (name) { return name === 'Console' && consoleOpen; } },
  Game: { getCurrentConsoleRef: function () { asked++; return selected; } },
};
const updates = [];
const controller = {
  on: function (name, fn) { if (name === 'update') updates.push(fn); },
  emitter: { emit: function () { }, on: function () { } },
};
function update() { updates.forEach(function (fn) { fn(); }); }

const mod = load(SERVICE, {
  '../../logging': { logError: function () { }, logTrace: function () { } },
  '../../messages': { MsgType: { ConsoleCommand: 0 } },
  '../../view/worldViewMisc': { localIdToRemoteId: localIdToRemoteId },
  './clientListener': { ClientListener: class { } },
});
new mod.ConsoleCommandsService(sp, controller);

// 6. Closed: nothing asked.
update(); update();
yes('6 with the console closed the selection is not asked for', asked === 0);

consoleOpen = true;
selected = refr(0xff000d12);
update();
yes('1 a server reference says its server id', printed.join('|') === 'Server id: ff00a1b3');
update(); update();
yes('4 the same selection again says nothing more', printed.length === 1);

selected = refr(0xff000d13);
update();
yes('4 the next selection is said (64-bit server id folded)', printed[printed.length - 1] === 'Server id: ff00a1b4');

selected = refr(0x14);
update();
yes('2 your own character says its server id', printed[printed.length - 1] === 'Server id: ff000a01');

const before = printed.length;
selected = refr(0x0001a2b3);
update();
yes('3 a plugin reference, same id on both, says nothing', printed.length === before);

selected = refr(0xff000d12);
update();
const afterAgain = printed.length;
consoleOpen = false;
update();
consoleOpen = true;
update();
yes('5 closed and opened again, the selection is said again', printed.length === afterAgain + 1 &&
    printed[printed.length - 1] === 'Server id: ff00a1b3');

console.log('\n' + pass + ' passed, ' + fail + ' failed');
process.exit(fail ? 1 : 0);
