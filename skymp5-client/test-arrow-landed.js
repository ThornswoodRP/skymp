// test-arrow-landed.js
//
//     node skymp5-client/test-arrow-landed.js
//
// Thornswood #8993. Arrows lying on the ground differed between people:
// every game drew its own, the shooter's from the shot and everyone else's
// from replaying the shooter's bow, and each landed where that game's own
// physics put it.
//
// The fix: when a person's arrow comes to rest in the world (the platform's
// arrowLanded), every game takes its own drawn arrow away, and the shooter's
// game alone tells the server where it lies, which puts that one arrow there
// for everybody (MpActor::PlaceLandedArrow, unit/ArrowLandedTest.cpp). An
// NPC's arrow is left as each game draws it, unless the server runs that NPC
// (Thornswood #10192): those are taken away everywhere. Bow shots go reliably, since the
// server places a landing only for an arrow it counted at the shot.
//
// WHAT THIS RUNS. The real arrowLandedService.ts with its types stripped,
// over stand-ins for skyrimPlatform and the client's modules.
'use strict';

const fs = require('fs');
const path = require('path');

const SERVICE = process.env.SERVICE || path.join(__dirname, 'src', 'services', 'services', 'arrowLandedService.ts');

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
  return new Function('__stub', js)(function (from) { return stubs[from] || {}; });
}

const PLAYER = 0x14;
const OTHER_PERSON = 0xff000801; // another person's character drawn here
const NPC = 0x0001a6a3;          // an NPC of the load order
const SPAWNED_NPC = 0xff000802;  // an NPC the server made, drawn here
const SERVER_NPC = 0xff000803;   // an NPC the server runs, drawn here
const IRON_ARROW = 0x0001397d;

function rig() {
  const w = { handlers: {}, sent: [] };
  const player = { getFormID: function () { return PLAYER; } };
  const sp = { Game: { getPlayer: function () { return player; } } };
  const worldView = {
    isPersonCopy: function (id) { return id === OTHER_PERSON; },
    isServerNpcCopy: function (id) { return id === SERVER_NPC; },
  };
  const controller = {
    on: function (ev, fn) { w.handlers[ev] = fn; },
    lookupListener: function (cls) { return cls === WorldViewStub ? worldView : null; },
    emitter: { emit: function (ev, arg) { if (ev === 'sendMessage') w.sent.push(arg); } },
  };
  return { w: w, sp: sp, controller: controller };
}
function WorldViewStub() { }

const mod = load(SERVICE, {
  'skyrimPlatform': {},
  './clientListener': { ClientListener: function () { } },
  '../../messages': { MsgType: { ArrowLanded: 35 } },
  '../../view/worldView': { WorldView: WorldViewStub },
  '../../logging': { logTrace: function () { } },
});

function arrow(shooterId) {
  const p = { disabled: false, deleted: false };
  p.disable = function () { p.disabled = true; };
  p.delete = function () { p.deleted = true; };
  return {
    projectile: p,
    shooter: shooterId === undefined ? undefined : { getFormID: function () { return shooterId; } },
    ammo: { getFormID: function () { return IRON_ARROW; } },
    stuckIn: undefined,
    x: 100.5, y: -200, z: 30, angleX: 12, angleY: 0, angleZ: 270,
  };
}

function land(e) {
  const r = rig();
  new mod.ArrowLandedService(r.sp, r.controller);
  r.w.handlers['arrowLanded'](e);
  return r.w;
}

{
  const e = arrow(PLAYER);
  const w = land(e);
  yes('A1 my own landed arrow is taken away from my screen', e.projectile.disabled && e.projectile.deleted);
  yes('A2 and the server is told where it lies, once', w.sent.length === 1);
  const m = w.sent[0] && w.sent[0].message;
  yes('A3 with its ammo, its place and how it is turned',
    !!m && m.t === 35 && m.ammoId === IRON_ARROW &&
    JSON.stringify(m.pos) === JSON.stringify([100.5, -200, 30]) &&
    JSON.stringify(m.rot) === JSON.stringify([12, 0, 270]));
  yes('A4 reliably, so a landing is never lost', w.sent[0] && w.sent[0].reliability === 'reliable');
}
{
  const e = arrow(OTHER_PERSON);
  const w = land(e);
  yes('B1 another person\'s landed arrow is taken away from my screen', e.projectile.disabled && e.projectile.deleted);
  yes('B2 and my game tells the server nothing of it', w.sent.length === 0);
}
for (const id of [NPC, SPAWNED_NPC]) {
  const e = arrow(id);
  const w = land(e);
  yes('C1 an NPC\'s arrow (' + id.toString(16) + ') stays as my game drew it, and nothing is sent',
    !e.projectile.disabled && !e.projectile.deleted && w.sent.length === 0);
}
{
  const e = arrow(SERVER_NPC);
  const w = land(e);
  yes('C2 an arrow the server had an NPC shoot is taken away from my screen, and nothing is sent',
    e.projectile.disabled && e.projectile.deleted && w.sent.length === 0);
}
{
  const e = arrow(undefined);
  const w = land(e);
  yes('D1 an arrow with no shooter left is not touched', !e.projectile.deleted && w.sent.length === 0);
}
{
  const e = arrow(PLAYER);
  e.projectile = undefined;
  const w = land(e);
  yes('D2 my arrow whose drawn copy is already gone is still told to the server', w.sent.length === 1);
}
{
  const src = fs.readFileSync(path.join(__dirname, 'src', 'services', 'services', 'playerBowShotService.ts'), 'utf8');
  yes('E1 bow and crossbow shots go reliably, since the server counts the arrows in the air from them',
    !/reliability:\s*"unreliable"/.test(src) && (src.match(/reliability:\s*"reliable"/g) || []).length === 2);
}

// Thornswood #8569. A spell can fire an arrow-type projectile: it sticks
// like an arrow, but no ammo fired it, so there is no item to put down.
// The platform used to drop such a landing before the scripts heard of it,
// so no screen took it away and each cast left one more stuck on the
// caster's screen and on each screen that replayed the cast.
function spellArrow(shooterId) {
  const e = arrow(shooterId);
  e.ammo = undefined;
  return e;
}
function landSafely(e) {
  try { return land(e); } catch (err) { return { sent: [], threw: String(err && err.message || err) }; }
}
{
  const e = spellArrow(PLAYER);
  const w = landSafely(e);
  yes('F1 my own spell\'s stuck projectile is taken away from my screen' + (w.threw ? ' (threw: ' + w.threw + ')' : ''),
    !w.threw && e.projectile.disabled && e.projectile.deleted);
  yes('F2 and the server is told nothing, as no ammo fired it and there is nothing to pick up',
    !w.threw && w.sent.length === 0);
}
{
  const e = spellArrow(OTHER_PERSON);
  const w = landSafely(e);
  yes('F3 another person\'s spell projectile, replayed here, is taken away from my screen',
    !w.threw && e.projectile.disabled && e.projectile.deleted && w.sent.length === 0);
}
{
  const e = spellArrow(NPC);
  const w = landSafely(e);
  yes('F4 an NPC\'s spell projectile stays as my game drew it', !w.threw && !e.projectile.deleted && w.sent.length === 0);
}
{
  const hook = fs.readFileSync(path.join(__dirname, '..', 'skyrim-platform', 'src', 'platform_se', 'skyrim_platform', 'ArrowLandedHook.cpp'), 'utf8');
  const skip = (hook.match(/if \(result != RE::ImpactResult::kStick[^)]*\)/) || [''])[0];
  yes('G1 the platform tells the scripts of a stuck arrow whatever fired it, ammo or a spell',
    /kStick/.test(skip) && !/ammoSource/.test(skip));
  yes('G2 and hands no ammo on for one no ammo fired, rather than dropping it',
    !/if \(!ammo\)\s*\{\s*continue;/.test(hook));
}

console.log('');
console.log(pass + ' passed, ' + fail + ' failed');
process.exit(fail ? 1 : 0);
