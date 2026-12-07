// test-person-no-talk.js
//
//     node skymp5-client/test-person-no-talk.js
//
// Thornswood #4584. Looking at another person drew Skyrim's own "Talk <name>"
// over Thornswood's look panel: the HUD's rollover read "TalkPatrickTestie"
// with the activation blocked, on Main on 24 Nov 2026. In SkyrimSE.exe
// 1.6.1170 that line is written only when the actor's CanTalkToPlayer is
// true, and CanTalkToPlayer reads the reference's ExtraCanTalkToPlayer before
// the race's Allow PC Dialogue flag. SpawnProcess now writes it false for a
// character with an appearance (spawnProcess.ts, the note on isPerson).
//
// What this holds:
//   A. A character with an appearance is made not talkable, once, after the
//      resurrect (the last reset) and before the put-back and the callback.
//   B. An NPC (no appearance) and a non-actor are never touched.
//   C. A reference gone before the end is not touched either.
//   D. Nothing in the client turns talking back on for anybody.
//
// WHAT THIS RUNS. The real spawnProcess.ts with its types stripped, over
// stand-ins for skyrimPlatform and the client's other modules. Read only.
'use strict';

const fs = require('fs');
const path = require('path');

const SRC = path.join(__dirname, 'src');
const PROCESS = process.env.SPAWNPROCESS || path.join(SRC, 'view', 'spawnProcess.ts');

let pass = 0;
let fail = 0;
function yes(what, cond) {
  if (cond) { pass++; console.log('PASS  ' + what); } else { fail++; console.log('FAIL  ' + what); }
}

function stripTypes(src) {
  const mod = require('module');
  if (typeof mod.stripTypeScriptTypes === 'function') {
    const warn = process.emitWarning;
    process.emitWarning = function () { };
    try { return mod.stripTypeScriptTypes(src, { mode: 'transform' }); } finally { process.emitWarning = warn; }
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
  js = js.replace(/^export\s+(class|const|let|function)\s+(\w+)/gm, function (m, kind, name) {
    exported.push(name);
    return kind + ' ' + name;
  });
  js += '\nreturn { ' + exported.join(', ') + ' };';
  return new Function('__stub', js)(function (from) {
    if (!(from in stubs)) throw new Error(path.basename(file) + ' imports ' + from + ', which this harness does not stand in for');
    return stubs[from];
  });
}

const TARGET = [1800, 2600, 60];
let calls = [];
const refs = new Map();

function make(id, isActor) {
  const r = {
    getFormID() { return id; },
    getBaseObject() { return { getFormID() { return 0x13bbd; } }; },
    setPosition() { calls.push(['setPosition', id]); return Promise.resolve(); },
    enable() { calls.push(['enable', id]); return Promise.resolve(); },
    setMotionType() { calls.push(['setMotionType', id]); return Promise.resolve(); },
  };
  if (isActor) {
    r.isActor = true;
    r.resurrect = function () { calls.push(['resurrect', id]); return Promise.resolve(); };
    r.allowPCDialogue = function (talk) { calls.push(['allowPCDialogue', id, talk]); };
  }
  refs.set(id, r);
  return r;
}

const sp = {
  Game: { getFormEx(id) { return refs.get(id) || null; } },
  ObjectReference: { from(f) { return f || null; } },
  Actor: { from(f) { return f && f.isActor ? f : null; } },
  MotionType: { Keyframed: 4 },
};

const { SpawnProcess } = load(PROCESS, {
  skyrimPlatform: sp,
  '../sync/appearance': { applyTints() { } },
  '../sync/movement': {},
  '../extensions/objectReferenceEx': { ObjectReferenceEx: { dealWithRef() { } } },
  './spawnTrace': { traceSpawnStart() { }, traceSpawnStage() { }, traceSpawnEnd() { } },
});

function flush() { return new Promise((ok) => setImmediate(ok)); }
async function settleAll() { for (let i = 0; i < 20; i++) await flush(); }
function names(id) { return calls.filter((c) => c[1] === id).map((c) => c[0]); }

(async function () {
  // ---- A: a person --------------------------------------------------------
  calls = [];
  const P = 0xff000a01;
  make(P, true);
  let calledAt = -1;
  new SpawnProcess({ name: 'Sera', raceId: 0x13746 }, TARGET, P, () => { calledAt = calls.length; });
  await settleAll();
  const p = names(P);
  const talk = calls.filter((c) => c[0] === 'allowPCDialogue');
  yes('A1 a character with an appearance is made not talkable: ' + JSON.stringify(talk),
      talk.length === 1 && talk[0][1] === P && talk[0][2] === false);
  yes('A2 after the resurrect, the last reset of the actor: ' + p.join(','),
      p.indexOf('allowPCDialogue') > p.indexOf('resurrect') && p.indexOf('resurrect') !== -1);
  yes('A3 before the put-back and before the callback',
      p.lastIndexOf('setPosition') > p.indexOf('allowPCDialogue') && calledAt > calls.findIndex((c) => c[0] === 'allowPCDialogue'));

  // ---- B: an NPC and a thing ------------------------------------------------
  calls = [];
  const N = 0xff000b02;
  make(N, true);
  new SpawnProcess(null, TARGET, N, () => { });
  await settleAll();
  yes('B1 an NPC (no appearance) keeps the game\'s own prompt: ' + names(N).join(','),
      names(N).indexOf('resurrect') !== -1 && names(N).indexOf('allowPCDialogue') === -1);
  calls = [];
  const K = 0xff000b03;
  make(K, false);
  new SpawnProcess({ name: 'not an actor' }, TARGET, K, () => { });
  await settleAll();
  yes('B2 a reference that is not an actor is left alone: ' + names(K).join(','),
      names(K).indexOf('setMotionType') !== -1 && names(K).indexOf('allowPCDialogue') === -1);

  // ---- C: gone before the end ------------------------------------------------
  calls = [];
  const G = 0xff000c04;
  const g = make(G, true);
  const realResurrect = g.resurrect;
  g.resurrect = function () { const r = realResurrect.call(g); refs.delete(G); return r; };
  new SpawnProcess({ name: 'Gone' }, TARGET, G, () => { });
  await settleAll();
  yes('C1 a person gone after the resurrect is not touched: ' + names(G).join(','),
      names(G).indexOf('allowPCDialogue') === -1);

  // ---- D: nothing turns it back on ---------------------------------------------
  const found = [];
  (function walk(dir) {
    for (const e of fs.readdirSync(dir, { withFileTypes: true })) {
      const f = path.join(dir, e.name);
      if (e.isDirectory()) { walk(f); continue; }
      if (!/\.ts$/.test(e.name)) continue;
      const text = fs.readFileSync(f, 'utf8');
      const re = /allowPCDialogue\s*\(([^)]*)\)/g;
      let m;
      while ((m = re.exec(text))) { found.push(path.relative(SRC, f).split(path.sep).join('/') + ' ' + m[1].trim()); }
    }
  })(SRC);
  yes('D1 the client calls allowPCDialogue only to turn talking off, in spawnProcess.ts: ' + JSON.stringify(found),
      found.length === 1 && found[0] === 'view/spawnProcess.ts false');

  console.log('');
  console.log(pass + ' passed, ' + fail + ' failed');
  process.exit(fail ? 1 : 0);
})().catch((e) => { console.log('FAIL  ' + (e && e.stack || e)); process.exit(1); });
