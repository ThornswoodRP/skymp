// test-destruction-stages.js
//
//     node skymp5-client/test-destruction-stages.js
//
// Thornswood #8582. The server keeps a destructible reference's damage and
// stage (a hanging oil lamp an arrow broke, an oil pool burning) and tells
// every client near it, in the property "destruction" and in what a
// reference is made by (destructionStage, destructionDamage). Each game
// shows it with its own destruction: ModelApplyUtils.applyModelDestruction
// damages the reference by what this game has not yet put on it, and mends
// it when the server says it is whole.
//
// WHAT THIS RUNS. The real view/modelApplyUtils.ts, its TypeScript types taken
// off (node's module.stripTypeScriptTypes, Node 22.13 or newer, or the
// typescript package), over a stand-in reference whose destruction stage
// follows the damage put on it, as the game's does.
//
// What it checks:
//   1. a reference this game holds whole is damaged to the server's stage;
//   2. a later stage adds only the damage not yet put on;
//   3. the same stage told again adds nothing;
//   4. a game already at or past the stage (the one that broke it) adds nothing;
//   5. a reference that streamed in again whole is damaged by all of it;
//   6. stage 0 mends a damaged reference, and leaves a whole one alone;
//   7. a missing or broken value reads as whole;
//   8. remoteServer.ts applies it on a stream and on an update;
//   9. hits on moveable statics reach the server (a lamp is one), statics' do not.
'use strict';

const fs = require('fs');
const path = require('path');

const ROOT = __dirname;
const MODEL = path.join(ROOT, 'src', 'view', 'modelApplyUtils.ts');
const REMOTE = path.join(ROOT, 'src', 'services', 'services', 'remoteServer.ts');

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

function load(file, stubs) {
  let js = stripTypes(fs.readFileSync(file, 'utf8').split('\r').join(''));
  js = js.replace(/^import\s+\{([^}]*)\}\s+from\s+["']([^"']+)["'];?/gm, function (m, names, from) {
    const list = names.split(',').map(function (n) { return n.trim(); }).filter(Boolean)
      .map(function (n) { return n.replace(/^type\s+/, '').replace(/\s+as\s+/, ': '); });
    return 'const { ' + list.join(', ') + ' } = __stub(' + JSON.stringify(from) + ');';
  });
  const exported = [];
  js = js.replace(/^export\s+(class|const|let|var|function)\s+(\w+)/gm, function (m, kind, name) {
    exported.push(name);
    return kind + ' ' + name;
  });
  js += '\nreturn { ' + exported.join(', ') + ' };';
  return new Function('__stub', js)(function (from) { return stubs[from] || {}; });
}

// A stand-in destructible: health 30, stages entered at 100%, 50% and 0% of
// it left (as Papyrus numbers them, 1 at the first damage, 2, 3).
const errors = [];
function makeRef(id) {
  const r = {
    taken: 0, calls: [],
    getFormID: function () { return id; },
    getCurrentDestructionStage: function () {
      if (r.taken <= 0) return 0;
      const left = 1 - r.taken / 30;
      return left <= 0 ? 3 : left <= 0.5 ? 2 : 1;
    },
    damageObject: function (d) {
      r.calls.push('damage ' + d);
      r.taken = Math.min(30, r.taken + d);
      return Promise.resolve();
    },
    clearDestruction: function () { r.calls.push('clear'); r.taken = 0; },
  };
  return r;
}

const M = load(MODEL, {
  skyrimPlatform: { ObjectReference: {}, Game: {}, FormType: {}, TextureSet: {}, NetImmerse: {} },
  '../sync/inventory': { applyInventory: function () { } },
  '../logging': { logError: function () { errors.push(Array.from(arguments).join(' ')); }, logTrace: function () { } },
}).ModelApplyUtils;

// 1 to 3.
const lamp = makeRef(0x1000);
M.applyModelDestruction(lamp, { stage: 1, damage: 5 });
yes('1. a reference this game holds whole is damaged to the server\'s stage',
  lamp.getCurrentDestructionStage() === 1 && lamp.calls.join(',') === 'damage 5');
M.applyModelDestruction(lamp, { stage: 2, damage: 20 });
yes('2. a later stage adds only the damage not yet put on',
  lamp.getCurrentDestructionStage() === 2 && lamp.calls.join(',') === 'damage 5,damage 15');
const c3 = lamp.calls.length;
M.applyModelDestruction(lamp, { stage: 2, damage: 20 });
yes('3. the same stage told again adds nothing', lamp.calls.length === c3);

// 4. The game that broke it.
const shot = makeRef(0x2000);
shot.taken = 30;
M.applyModelDestruction(shot, { stage: 2, damage: 20 });
yes('4. a game already past the stage adds nothing', shot.calls.length === 0 && shot.getCurrentDestructionStage() === 3);

// 5. Streamed in again, whole: the game forgot what it was given.
lamp.taken = 0;
M.applyModelDestruction(lamp, { stage: 2, damage: 20 });
yes('5. a reference that streamed in again whole is damaged by all of it',
  lamp.calls[lamp.calls.length - 1] === 'damage 20' && lamp.getCurrentDestructionStage() === 2);

// 6. Mended.
M.applyModelDestruction(lamp, { stage: 0, damage: 0 });
yes('6a. stage 0 mends a damaged reference', lamp.taken === 0 && lamp.calls[lamp.calls.length - 1] === 'clear');
const whole = makeRef(0x3000);
M.applyModelDestruction(whole, { stage: 0, damage: 0 });
yes('6b. and leaves a whole one alone', whole.calls.length === 0);
M.applyModelDestruction(lamp, { stage: 1, damage: 5 });
yes('6c. damaged again after mending, it is damaged by all of it', lamp.calls[lamp.calls.length - 1] === 'damage 5');

// 7. Missing or broken.
const odd = makeRef(0x4000);
M.applyModelDestruction(odd, undefined);
M.applyModelDestruction(odd, { stage: NaN, damage: 'x' });
yes('7. a missing or broken value reads as whole', odd.calls.length === 0);
yes('7b. and nothing logged an error', errors.length === 0);

// 8. Wired in.
const remote = fs.readFileSync(REMOTE, 'utf8');
yes('8a. remoteServer.ts applies it when a reference is made',
  /applyModelDestruction\(refr, \{\s*stage: msg\.props\.destructionStage \?\? 0,\s*damage: msg\.props\.destructionDamage \?\? 0,?\s*\}\)/.test(remote));
yes('8b. and on the "destruction" update',
  /propName === 'destruction'\)\s*\{\s*ModelApplyUtils\.applyModelDestruction\(refr, msgData as DestructionModel\)/.test(remote));

// 9. Hits on moveable statics.
const hits = fs.readFileSync(path.join(ROOT, 'src', 'services', 'services', 'hitService.ts'), 'utf8');
yes('9a. hits on statics are left out', /if \(type === FormType\.Static\) \{\s*return;/.test(hits));
yes('9b. hits on moveable statics are not', !/FormType\.MovableStatic/.test(hits));

console.log(`\n${pass} passed, ${fail} failed`);
process.exit(fail ? 1 : 0);
