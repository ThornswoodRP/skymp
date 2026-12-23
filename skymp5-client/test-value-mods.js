// test-value-mods.js
//
//     node skymp5-client/test-value-mods.js
//
// Thornswood #9919. Odin's frost spells slow with a script (ODN_Slow_Script:
// ModActorValue on SpeedMult and CarryWeight), every script runs on the
// server, and a person's own game moves them. The server says what scripts
// hold on their values ("valueMods"); this game puts it on.
//
// WHAT THIS RUNS. The real valueModsService.ts and the real deserializeArg of
// spSnippetService.ts and applyCriticalStage of formView.ts, their types
// taken off, over a stand-in game.
//
// What it checks:
//   1. a slow goes on once, SpeedMult before CarryWeight, however many frames;
//   2. a second slow at once puts only the difference on;
//   3. it comes off whole, SpeedMult before CarryWeight again;
//   4. a reload of the script (storage kept) puts nothing on twice, and a
//      loaded save starts with nothing on;
//   5. another character of the same person has none of the first one's;
//   6. an argument the server sends as nothing is None to the game;
//   7. a body that came apart is told so once, is not seen at the last stage,
//      and is whole again when the server says so.
'use strict';

const fs = require('fs');
const path = require('path');
const mod = require('module');
const SRC = path.join(__dirname, 'src');

let pass = 0;
let fail = 0;
function yes(what, cond) {
  if (cond) { pass++; console.log('PASS  ' + what); }
  else { fail++; console.log('FAIL  ' + what); }
}
function stripTypes(src) {
  if (typeof mod.stripTypeScriptTypes === 'function') {
    const warn = process.emitWarning;
    process.emitWarning = function () { };
    try { return mod.stripTypeScriptTypes(src, { mode: 'transform' }); }
    finally { process.emitWarning = warn; }
  }
  const ts = require('typescript');
  return ts.transpileModule(src, {
    compilerOptions: { target: ts.ScriptTarget.ES2019, module: ts.ModuleKind.ESNext },
  }).outputText;
}
const read = function () {
  return fs.readFileSync(path.join.apply(path, [SRC].concat([].slice.call(arguments))), 'utf8').split('\r').join('');
};

const js = stripTypes(read('services', 'services', 'valueModsService.ts'))
  .replace(/^import .*$/gm, '').replace('export class', 'class') + '\nreturn ValueModsService;';
const RemoteServer = function () { };
const ValueModsService = new Function('ClientListener', 'RemoteServer', js)(class { }, RemoteServer);

const calls = [];
const world = { forms: [], playerCharacterFormIdx: 0 };
const sp = {
  storage: {},
  Game: { getPlayer: function () { return { modActorValue: function (n, d) { calls.push([n, Math.round(d * 1000) / 1000]); } }; } },
};
let on = {};
function start() {
  on = {};
  return new ValueModsService(sp, {
    on: function (name, f) { on[name] = f; },
    lookupListener: function () { return { getWorldModel: function () { return world; } }; },
  });
}
function took() { return JSON.stringify(calls.splice(0)); }
start();
on.update();
yes('no character yet: nothing is done', took() === '[]');

world.forms[0] = { valueMods: [['SpeedMult', -50], ['CarryWeight', -0.01]] };
on.update(); on.update(); on.update();
yes('a slow goes on once, SpeedMult first', took() === '[["SpeedMult",-50],["CarryWeight",-0.01]]');

world.forms[0].valueMods = [['SpeedMult', -80], ['CarryWeight', -0.02]];
on.update();
yes('a second one puts only the difference on', took() === '[["SpeedMult",-30],["CarryWeight",-0.01]]');

start();
on.update();
yes('a reload of the script puts nothing on twice', took() === '[]');

world.forms[0].valueMods = [];
on.update(); on.update();
yes('it comes off whole, SpeedMult first', took() === '[["SpeedMult",80],["CarryWeight",0.02]]');

world.forms[0].valueMods = [['SpeedMult', -50]];
on.update(); took();
on.loadGame();
on.update();
yes('a loaded save starts with none on', took() === '[["SpeedMult",-50]]');

world.forms[0] = {};
on.update();
yes('another character has none of the first one\'s', took() === '[["SpeedMult",50]]');

yes('the client starts the service', /new ValueModsService\(sp, controller\)/.test(read('index.ts')));

// A method's text, from its name to the line that closes it.
function method(src, start) {
  const a = src.indexOf(start);
  const b = src.indexOf('\n  }', a);
  return stripTypes('class X {\n' + src.slice(a, b + 4) + '\n}\n') + '\nreturn X;';
}
const Snippets = new Function('remoteIdToLocalId', method(read('services', 'services', 'spSnippetService.ts'),
  '  private deserializeArg('))(function (id) { return id; });
const snippets = new Snippets();
yes('an argument sent as nothing is None', snippets.deserializeArg(null) === null && snippets.deserializeArg(undefined) === null);
yes('and a plain one is itself', snippets.deserializeArg(0) === 0 && snippets.deserializeArg(false) === false);

const told = [];
const View = new Function('Actor', method(read('view', 'formView.ts'), '  private applyCriticalStage('))({
  from: function (r) {
    return r.actor ? { setCriticalStage: function (n) { told.push('stage ' + n); }, setAlpha: function (a) { told.push('alpha ' + a); } } : null;
  },
});
const view = new View();
view.refrId = 5; view.criticalStage = 0; view.criticalStageOn = 0;
const body = { actor: true };
view.applyCriticalStage(body, 0);
yes('a whole body is told nothing', told.length === 0);
view.applyCriticalStage(body, 3); view.applyCriticalStage(body, 3);
yes('one that comes apart is told once', told.splice(0).join() === 'stage 3');
view.applyCriticalStage(body, 4);
yes('and is not seen at the last stage', told.splice(0).join() === 'stage 4,alpha 0');
view.applyCriticalStage(body, 0);
yes('and is whole again when the server says so', told.splice(0).join() === 'stage 0,alpha 1');
view.applyCriticalStage({}, 4);
yes('a thing that is no actor is left alone', told.length === 0);

console.log('\n' + pass + ' passed, ' + fail + ' failed');
process.exit(fail ? 1 : 0);
