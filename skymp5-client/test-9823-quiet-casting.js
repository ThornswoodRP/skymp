// test-9823-quiet-casting.js
//
//     node skymp5-client/test-9823-quiet-casting.js
//
// Thornswood #9823, Quiet Casting. The server says whose spells make no sound
// ("castsQuietly").
//
// WHAT THIS RUNS. The real quietCasting.ts, quietCastingService.ts and the
// real applyCastsQuietly of formView.ts, their types taken off, over a
// stand-in game.
//
// What it checks:
//   1. one's own character is quiet as long as the server says, told once a
//      change, and told whatever it is after a reload of the script;
//   2. somebody else's copy is quiet, a new copy of them too, and the id of
//      a copy that is gone is taken off;
//   3. the hook answers for the engine's PrepareSound, in Hooks.cpp's list.
'use strict';

const fs = require('fs');
const path = require('path');
const mod = require('module');
const SRC = path.join(__dirname, 'src');
const SP = path.join(__dirname, '..', 'skyrim-platform', 'src', 'platform_se', 'skyrim_platform');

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
const file = function (f) { return fs.readFileSync(f, 'utf8').split('\r').join(''); };
const read = function () { return file(path.join.apply(path, [SRC].concat([].slice.call(arguments)))); };
const plain = function (src) { return stripTypes(src).replace(/^import .*$/gm, '').replace(/^export /gm, ''); };

const calls = [];
function took() { return calls.splice(0).join(', '); }
const setCastsQuietly = new Function('sp', plain(read('view', 'quietCasting.ts')) + '\nreturn setCastsQuietly;')({
  setCastsQuietly: function (id, quiet) { calls.push(id.toString(16) + (quiet ? ' quiet' : ' heard')); },
});

// ---- one's own character
const world = { forms: [], playerCharacterFormIdx: 0 };
let on = {};
const Service = new Function('ClientListener', 'RemoteServer', 'setCastsQuietly',
  plain(read('services', 'services', 'quietCastingService.ts')) + '\nreturn QuietCastingService;')(class { }, function () { }, setCastsQuietly);
function start() {
  on = {};
  return new Service({}, {
    on: function (name, f) { on[name] = f; },
    lookupListener: function () { return { getWorldModel: function () { return world; } }; },
  });
}
start();
on.update();
yes('before there is a character nothing is said', took() === '');
world.forms[0] = {};
on.update(); on.update();
yes('one\'s own character is heard, told once', took() === '14 heard');
world.forms[0].castsQuietly = true;
on.update(); on.update();
yes('with the perk their spells are quiet, told once', took() === '14 quiet');
start();
on.update(); on.update();
yes('a reload of the script says it again, once', took() === '14 quiet');
world.forms[0] = undefined;
on.update();
world.forms[0] = {};
on.update();
yes('another character without the perk is heard', took() === '14 heard');
yes('the client starts the service', /new QuietCastingService\(sp, controller\)/.test(read('index.ts')));

// ---- somebody else
const src = read('view', 'formView.ts');
const a = src.indexOf('  private applyCastsQuietly(');
const View = new Function('setCastsQuietly',
  stripTypes('class X {\n' + src.slice(a, src.indexOf('\n  }', a) + 4) + '\n}\n') + '\nreturn X;')(setCastsQuietly);
const view = new View();
view.quietOn = 0;
view.applyCastsQuietly(0);
yes('somebody without the perk is left alone', took() === '');
view.applyCastsQuietly(0xff000005); view.applyCastsQuietly(0xff000005);
yes('somebody with it is quiet, told once', took() === 'ff000005 quiet');
view.applyCastsQuietly(0xff000006);
yes('a new copy of them is quiet and the old id heard', took() === 'ff000005 heard, ff000006 quiet');
view.applyCastsQuietly(0); view.applyCastsQuietly(0);
yes('and is heard again once it ends', took() === 'ff000006 heard');
yes('the view says it from the model',
  /this\.applyCastsQuietly\(model\.castsQuietly === true \? this\.refrId : 0\);/.test(src));
const d = src.slice(src.indexOf('\n  destroy(): void {'));
yes('a view that goes takes its id off', /this\.applyCastsQuietly\(0\);/.test(d.slice(0, d.indexOf('\n  }\n'))));

// ---- the engine
yes('the engine asks the list before a spell\'s sound is made ready',
  /write_vfunc\(0x1B, PrepareSound\)/.test(file(path.join(SP, 'QuietCastingHook.cpp')))
  && /QuietCastingHook::Install\(\);/.test(file(path.join(SP, 'Hooks.cpp')))
  && /exports\.Set\(\s*"setCastsQuietly"/.test(file(path.join(SP, 'DevApi.h'))));

console.log('\n' + pass + ' passed, ' + fail + ' failed');
process.exit(fail ? 1 : 0);
