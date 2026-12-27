// test-9057-hook-scripts.js
//
//     node skymp5-client/test-9057-hook-scripts.js
//
// Thornswood #9057. The client's hooks that change or blank an animation
// event are hook scripts now: source text the fork runs on the game thread
// that sends the event, in QuickJS (QuickJSHookEngine.cpp), so the game no
// longer stops for the client's script thread. A script sees only its ctx,
// hooksStorage and what it declares itself, so whatever it used to read from
// the client's variables is kept in hooksStorage instead.
//
// WHAT THIS RUNS. The real sync/animation.ts, services/deathService.ts,
// services/sweetTaffyPlayerCombatService.ts and
// services/blockedAnimationsService.ts, their TypeScript types taken off, over
// a stand-in Skyrim Platform whose hooks are the fork's: each script compiled
// the way QuickJSHookEngine::Compile wraps it, in a function that sees
// nothing of the client (new Function, so a script that reached for a client
// variable would throw here as it would in QuickJS), run in the order added,
// each matched against the name the scripts before it left; hooksStorage with
// HooksStorage's rules; handler objects told afterwards, with the name the
// game got.
//
// What it checks:
//   1. every hook that changes an event is a script, and each compiles alone;
//   2. idles on other people's actors play only when the network sent them,
//      one for each, and the game's own are blanked;
//   3. an actor whose own attacks are off plays only the attacks the network
//      sent; ShowRaceMenu's forced event is blanked;
//   4. killmoves play only for an attacker the server paired;
//   5. a dead character plays only what the death allows (Ragdoll), and
//      everything again once alive;
//   6. with SweetPie, the stamina and sprint gates read the stamina the
//      update last read;
//   7. a handler (AnimationSource) is told after the game, with the name the
//      game got, and changes nothing.
'use strict';

const fs = require('fs');
const path = require('path');

const ROOT = __dirname;
const SRC = path.join(ROOT, 'src');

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
  js = js.replace(/^export\s+(class|const|let|var|function)\s+(\w+)/gm, function (m, kind, name) {
    exported.push(name);
    return kind + ' ' + name;
  });
  js += '\nreturn { ' + exported.join(', ') + ' };';
  return new Function('__stub', js)(function (from) { return stubs[from] || {}; });
}

// HooksStorage's rules.
const stored = new Map();
const hooksStorage = {
  get: function (k) { return stored.get(k); },
  set: function (k, v) {
    if (typeof v === 'boolean' || typeof v === 'number' || typeof v === 'string') stored.set(k, v);
    else stored.delete(k);
  },
  has: function (k) { return stored.has(k); },
  erase: function (k) { stored.delete(k); },
  add: function (k, d) {
    const n = (typeof stored.get(k) === 'number' ? stored.get(k) : 0) + (d === undefined ? 1 : d);
    if (n <= 0) stored.delete(k); else stored.set(k, n);
    return n;
  },
  take: function (k) {
    const v = stored.get(k);
    if (v === true) { stored.delete(k); return true; }
    if (typeof v === 'number' && v > 0) { hooksStorage.add(k, -1); return true; }
    return false;
  },
};

// QuickJSHookEngine::Compile's wrapping.
function compileHookScript(source) {
  const wrapped = '(function () {\n' + source +
    '\n;return [typeof enter === "function" ? enter : undefined, typeof leave === "function" ? leave : undefined];\n})()';
  const fns = new Function('hooksStorage', 'require', 'process', 'module', 'exports', 'return ' + wrapped)(hooksStorage);
  if (!fns[0] && !fns[1]) throw new Error('A hook script must define enter(ctx), leave(ctx) or both');
  return { enter: fns[0], leave: fns[1] };
}

const scripts = [];
const handlers = [];
const compileErrors = [];
const hooks = {
  sendAnimationEvent: {
    add: function (h, minId, maxId, pattern) {
      if (typeof h === 'string') {
        try {
          scripts.push({ h: compileHookScript(h), minId: minId, maxId: maxId, pattern: pattern, source: h });
        } catch (e) {
          compileErrors.push(String(e));
        }
      } else {
        handlers.push({ h: h, minId: minId, maxId: maxId, pattern: pattern });
      }
      return scripts.length + handlers.length;
    },
  },
};
function matches(x, selfId, name) {
  if (x.minId !== undefined && selfId < x.minId) return false;
  if (x.maxId !== undefined && selfId > x.maxId) return false;
  if (x.pattern === undefined) return true;
  if (x.pattern.endsWith('*')) return name.startsWith(x.pattern.slice(0, -1));
  if (x.pattern.startsWith('*')) return name.endsWith(x.pattern.slice(1));
  return name === x.pattern;
}
let scriptErrors = [];
const playedLog = [];
function played(id, name) { return playedLog.some(function (p) { return p[0] === id && p[1] === name; }); }
// One event as the fork runs it: the scripts on the game thread, then the
// game, then (later, on the script thread) the handlers.
const toldLater = [];
function gameSends(selfId, name, succeeded) {
  if (succeeded === undefined) succeeded = true;
  let current = name;
  const kept = [];
  scripts.forEach(function (x) {
    if (!matches(x, selfId, current)) return;
    const ctx = { selfId: selfId, animEventName: current, storage: new Map() };
    try {
      if (x.h.enter) x.h.enter(ctx);
      if (typeof ctx.animEventName === 'string') current = ctx.animEventName;
    } catch (e) {
      scriptErrors.push(String(e));
    }
    if (x.h.leave) kept.push([x, ctx]);
  });
  kept.forEach(function (k) {
    k[1].animationSucceeded = succeeded && current !== '';
    k[0].h.leave(k[1]);
  });
  const finalName = current;
  playedLog.push([selfId, finalName]);
  const ok = succeeded && finalName !== '';
  handlers.forEach(function (x) {
    if (!matches(x, selfId, finalName)) return;
    toldLater.push(function () {
      const ctx = { selfId: selfId, animEventName: finalName, storage: new Map() };
      if (x.h.enter) x.h.enter(ctx);
      ctx.animationSucceeded = ok;
      if (x.h.leave) x.h.leave(ctx);
    });
  });
  return finalName;
}
function tellHandlers() { toldLater.splice(0).forEach(function (f) { f(); }); }

const gameThread = [];
function runGameThread() { gameThread.splice(0).forEach(function (f) { f(); }); }
const Debug = {
  sendAnimationEvent: function (r, name) {
    const id = r.getFormID();
    gameThread.push(function () { gameSends(id, name); });
  },
};
let stamina = 100;
let sprinting = false;
const updates = [];
const player = {
  getFormID: function () { return 0x14; },
  getActorValue: function () { return stamina; },
  isSprinting: function () { return sprinting; },
  startDeferredKill: function () { },
  setDontMove: function () { },
  pushActorAway: function () { },
  isDead: function () { return false; },
  getAnimationVariableBool: function () { return false; },
  getEquippedWeapon: function () { return null; },
};
const skyrimPlatform = {
  Debug: Debug,
  hooks: hooks,
  hooksStorage: hooksStorage,
  Actor: { from: function (x) { return x; } },
  ObjectReference: { from: function () { return null; } },
  printConsole: function () { },
  Utility: { wait: function () { return { then: function () { } }; } },
  Game: {
    getFormEx: function () { return null; },
    getPlayer: function () { return player; },
    getModCount: function () { return 1; },
    getModName: function () { return 'SweetPie.esp'; },
  },
  GlobalVariable: { from: function () { return { setValue: function () { } }; } },
  WeaponType: new Proxy({}, { get: function () { return 0; } }),
  storage: {},
  setCollision: function () { },
};
const sp = Object.assign({}, skyrimPlatform);
const listeners = {};
const onceUpdates = [];
const controller = {
  once: function (name, fn) { if (name === 'update') onceUpdates.push(fn); },
  on: function (name, fn) { if (name === 'update') updates.push(fn); },
  emitter: { on: function (name, fn) { listeners[name] = fn; } },
  lookupListener: function () { return { safeRemoveRagdollFromWorld: function () { } }; },
};
function update() {
  updates.slice().forEach(function (f) { f(); });
  onceUpdates.splice(0).forEach(function (f) { f(); });
}

const logging = { logTrace: function () { }, logError: function () { } };
const animation = load(path.join(SRC, 'sync', 'animation.ts'), {
  skyrimPlatform: skyrimPlatform,
  './movement': {},
  './movementApply': { applyWeapDrawn: function () { } },
});
class ClientListener { }
const death = load(path.join(SRC, 'services', 'services', 'deathService.ts'), {
  skyrimPlatform: skyrimPlatform,
  '../events/applyDeathStateEvent': {},
  '../events/applyKillMoveEvent': {},
  './clientListener': { ClientListener: ClientListener },
  '../../lib/errors': { RespawnNeededError: class extends Error { } },
  '../../sync/animation': animation,
  './ragdollService': { RagdollService: class { } },
  '../../logging': logging,
});
const taffy = load(path.join(SRC, 'services', 'services', 'sweetTaffyPlayerCombatService.ts'), {
  skyrimPlatform: skyrimPlatform,
  './clientListener': { ClientListener: ClientListener },
  '../../logging': logging,
});
const blocked = load(path.join(SRC, 'services', 'services', 'blockedAnimationsService.ts'), {
  './clientListener': { ClientListener: ClientListener },
});

new death.DeathService(sp, controller);
new taffy.SweetTaffyPlayerCombatService(sp, controller);
new blocked.BlockedAnimationsService(sp, controller);
animation.setupHooks();
update(); // the services' once('update') set the rest up
const source = new animation.AnimationSource(player);

function refr(id) {
  return { getFormID: function () { return id; }, is3DLoaded: function () { return true; } };
}
let changes = 0;
function fromNetwork(id, name) {
  changes++;
  animation.applyAnimation(refr(id), { animEventName: name, numChanges: changes }, { lastNumChanges: 0, useAnimOverrides: false });
}

// 1.
yes('1a. no hook script failed to compile', compileErrors.length === 0);
yes('1b. the gates are scripts (animation, killmove, stagger, dead, five stamina kinds and sprint, block)', scripts.length >= 12);

const B = 0xff000a01;

// 2. Idles.
yes('2a. the game\'s own idle on someone else is blanked', gameSends(B, 'IdleWave') === '');
fromNetwork(B, 'IdleWave');
runGameThread();
yes('2b. one from the network plays, and the next local one is blanked again', played(B, 'IdleWave') && gameSends(B, 'IdleWave') === '');
fromNetwork(B, 'IdleWave');
fromNetwork(B, 'IdleWave');
yes('2c. two queued are counted', hooksStorage.get('skymp.idleAllowed.' + B + ':IdleWave') === 2);
runGameThread();
yes('2d. both play and none is left', !hooksStorage.has('skymp.idleAllowed.' + B + ':IdleWave'));
yes('2e. your own idle is not touched', gameSends(0x14, 'IdleWave') === 'IdleWave');

// 3. Default animations off.
animation.setDefaultAnimsDisabled(B, true);
yes('3a. a local attack on that actor is blanked', gameSends(B, 'attackStart') === '');
fromNetwork(B, 'attackStart');
yes('3b. a network attack is let through once', hooksStorage.get('skymp.attackAllowed.' + B + ':attackStart') === true);
runGameThread();
yes('3c. and used up', !hooksStorage.has('skymp.attackAllowed.' + B + ':attackStart'));
animation.setDefaultAnimsDisabled(B, false);
yes('3d. back on: attacks play', gameSends(B, 'attackStart') === 'attackStart');
yes('3e. ShowRaceMenu\'s forced event is blanked', gameSends(0x14, 'OffsetBoundStandingPlayerInstant') === '');

// 4. Killmoves.
yes('4a. a killmove on someone else is blanked', gameSends(B, 'KillMove1HMDecap') === '');
const attacker = { getFormID: function () { return B; }, playIdleWithTarget: function () { return true; } };
const target = { getFormID: function () { return 0xff000a02; } };
sp.Idle = { from: function () { return {}; } };
sp.Game.getFormEx = function () { return {}; };
listeners.applyKillMoveEvent({ attacker: attacker, target: target, idle: 1 });
yes('4b. a paired attacker\'s killmove plays', gameSends(B, 'KillMove1HMDecap') === 'KillMove1HMDecap');
sp.Game.getFormEx = function () { return null; };

// #9534. The actor is translating to the last place the server sent
// and keeping an offset while it runs. Neither may hold it upright.
const calls = [];
const draugr = {
  getFormID: () => 0xff000b01,
  isDead: () => false,
  getWorldSpace: () => ({ getFormID: () => 60 }),
  getPositionX: () => 0,
  getPositionY: () => 0,
  getPositionZ: () => 0,
  getAngleX: () => 0,
  getAngleY: () => 0,
  getAngleZ: () => 90,
  stopTranslation: () => calls.push('stop'),
  clearKeepOffsetFromActor: () => calls.push('clear'),
  endDeferredKill: () => calls.push('end'),
  kill: () => calls.push('kill'),
};
listeners.applyDeathStateEvent({ actor: draugr, isDead: true });
yes('the game lets go of both movement controls before a nearby NPC dies',
    calls.join(',') === 'stop,clear,end,kill');
calls.length = 0;
draugr.isDead = () => true;
listeners.applyDeathStateEvent({ actor: draugr, isDead: true });
yes('a second death message leaves the fallen NPC alone', calls.length === 0);

// #9716. A fleeing animal can still be running to the last place sent
// when the death message stops its movement. Start its fall there.
sp.WorldSpace = { from: (x) => x };
sp.Cell = { from: () => null };
sp.Game.getFormEx = (id) => id;
sp.TESModPlatform = { moveRefrToPosition: (actor, cell, world, x, y, z) => {
  if (actor !== draugr || world.getFormID() !== 60) throw Error('wrong reference');
  calls.push('place ' + [x, y, z].join('/'));
} };
draugr.isDead = () => false;
const fall = (pos, worldOrCell = 60) => {
  calls.length = 0;
  listeners.applyDeathStateEvent({ actor: draugr, isDead: true, deathPlace: { pos, worldOrCell } });
  return calls.join(',');
};
yes('a distant body starts falling at its last server place before the kill',
    fall([600, 7, 10]) === 'stop,clear,place 600/7/10,end,kill');
yes('a nearby death leaves the NPC where it fell', fall([5, 0, 0]) === 'stop,clear,end,kill');
yes('a different world never moves a dying actor', fall([800, 0, 0], 99) === 'stop,clear,end,kill');
yes('a bad coordinate leaves the death intact', fall([Infinity, 0, 0]) === 'stop,clear,end,kill');
calls.length = 0;

// A paired kill owns both actors until the animation graph lets go.
let paired = true;
attacker.getAnimationVariableBool = () => paired;
sp.Game.getFormEx = (id) => id === B ? attacker : id === draugr.getFormID() ? draugr : {};
draugr.isDead = () => false;
listeners.applyKillMoveEvent({ attacker, target: draugr, idle: 1 });
fall([600, 7, 10]);
update();
yes('the paired death keeps its animation until the pair ends', calls.length === 0);
paired = false;
update();
yes('the paired NPC lets go after the attacker leaves the pair',
    calls.join(',') === 'stop,clear,end,kill');
sp.Game.getFormEx = () => null;

// 5. Dead.
yes('5a. alive: every event plays', gameSends(0x14, 'jumpStart') === 'jumpStart');
listeners.applyDeathStateEvent({ actor: player, isDead: true });
yes('5b. dead: other events are blanked', gameSends(0x14, 'jumpStart') === '');
yes('5c. dead: the Ragdoll the death allows plays', gameSends(0x14, 'Ragdoll') === 'Ragdoll');
player.isDead = function () { return true; };
listeners.applyDeathStateEvent({ actor: player, isDead: false });
yes('5d. alive again: everything plays', gameSends(0x14, 'jumpStart') === 'jumpStart' && !hooksStorage.has('skymp.allowedPlayerAnimations'));

// 6. Stamina.
stamina = 5;
update();
yes('6a. low stamina blanks a sprint', gameSends(0x14, 'SprintStart') === '');
yes('6b. and an attack (7)', gameSends(0x14, 'attackStartRightHand') === '');
stamina = 20;
update();
yes('6c. 20 stamina: an attack plays', gameSends(0x14, 'attackStartRightHand') === 'attackStartRightHand');
yes('6d. 20 stamina: a power attack (35) does not', gameSends(0x14, 'attackPowerStartForward') === '');
sprinting = true;
update();
yes('6e. sprinting blanks a block', gameSends(0x14, 'blockStart') === '');
sprinting = false;
update();
yes('6f. not sprinting: a block plays', gameSends(0x14, 'blockStart') === 'blockStart');

// 7. A handler is told later, with what the game got.
tellHandlers();
const before = source.getAnimation().numChanges;
gameSends(0x14, 'weaponSwing');
yes('7a. AnimationSource is not told inside the game\'s call', source.getAnimation().numChanges === before);
tellHandlers();
yes('7b. it is told afterwards, with the name', source.getAnimation().numChanges === before + 1 && source.getAnimation().animEventName === 'weaponSwing');
stamina = 0;
update();
gameSends(0x14, 'SprintStart');
tellHandlers();
yes('7c. a blanked event is not counted as played', source.getAnimation().animEventName === 'weaponSwing');

yes('no script threw', scriptErrors.length === 0);
if (scriptErrors.length) console.log(scriptErrors.join('\n'));
if (compileErrors.length) console.log(compileErrors.join('\n'));

console.log('');
console.log(pass + ' passed, ' + fail + ' failed');
process.exit(fail ? 1 : 0);
