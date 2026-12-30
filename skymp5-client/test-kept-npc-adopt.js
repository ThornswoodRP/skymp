// test-kept-npc-adopt.js
//
//     node skymp5-client/test-kept-npc-adopt.js
//
// Thornswood #2483. The server sends every actor below 0xff000000 with
// 0x100000000 added (PartOne.cpp), so a kept, plugin-placed NPC reaches the
// client as 0x1xxxxxxxx. formView.ts sent all of those down the spawn branch:
// player.placeAtMe made a second reference and only that one was protected
// from the world cleaner, which deletes one random actor a frame. The
// plugin's own copy stood at its authored spot until it was picked, so a kept
// trader or animal stood twice.
//
// The fix: take the placed reference (refrId - 0x100000000) as the view's
// reference when it is loaded, not deleted and of the same base (a disabled one
// too since #8886: the last plugin switches kept actors off); spawn only when it
// is not. On destroy an adopted reference gives back its protection and is
// switched off, never deleted as if this view had spawned it.
//
// WHAT THIS RUNS. The real formView.ts with its types stripped, over stand-ins
// for skyrimPlatform and the client's modules. Run it against the code before
// the change with FORMVIEW=<that file>: the adoption cases fail there.
'use strict';

const fs = require('fs');
const path = require('path');

const FORMVIEW = process.env.FORMVIEW || path.join(__dirname, 'src', 'view', 'formView.ts');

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

const NPC = 43;
const KEPT = 0x0001a67c;          // a trader placed by a plugin
const WIRE = KEPT + 0x100000000;  // how the server sends it
const BASE = 0x00013bbd;

function rig(realSpawn = false) {
  const w = { once: [], wc: [], deleted: [], disabled: [], spawnedAt: [], spawnProcess: [], forms: {}, nextId: 0xff000100 };
  const baseForm = { getFormID: function () { return BASE; }, getType: function () { return NPC; } };
  w.base = baseForm;
  function actor(id, base) {
    const a = {
      actor: true, id: id, disabledFlag: false, deletedFlag: false,
      getFormID: function () { return id; },
      getPositionX: () => 1, getPositionY: () => 2, getPositionZ: () => 3,
      getBaseObject: function () { return base; },
      isDeleted: function () { return a.deletedFlag; },
      isDisabled: function () { return a.disabledFlag; },
      disableNoWait: function () { a.disabledFlag = true; w.disabled.push(id); },
      delete: function () { a.deletedFlag = true; w.deleted.push(id); },
      getRace: function () { return null; },
      isInDialogueWithPlayer: () => false, getDialogueTarget: () => null, isDead: () => false,
      disable: function () { a.disableNoWait(); return { then(fn) { fn(); } }; },
      setActorValue: function () { }, setDisplayName: function () { }, setAngle: function () { },
      startDeferredKill: function () { },
    };
    w.forms[id] = a;
    return a;
  }
  w.actor = actor;
  const player = actor(0x14, null);
  player.placeAtMe = function (b) { const id = w.nextId++; w.spawnedAt.push(id); return actor(id, b); };
  w.forms[BASE] = baseForm;
  w.links = new Map();
  w.getOff = [];
  player.dismount = () => { w.getOff.push(0x14); return true; };
  const sp = {
    getMountInteraction: id => w.links.get(id) || { horse: 0, rider: 0, camera: false, transitioning: false },
    once: function (ev, fn) { w.once.push(fn); return {}; },
    printConsole: function () { },
    destroyText: function () { },
    Game: { getPlayer: function () { return player; }, getFormEx: function (id) { return w.forms[id] || null; } },
    ObjectReference: { from: function (f) { return f || null; } },
    Actor: { from: function (f) { return f && f.actor ? f : null; } },
    TESModPlatform: { setWeaponDrawnMode: function () { } },
    FormType: { NPC: NPC },
    storage: {},
    Utility: {},
  };
  const controller = {
    once: sp.once,
    on: (ev, fn) => { if (ev === 'update') w.clean = fn; },
    emitter: { on(ev, fn) { if (ev === 'gameLoad') w.gameLoad = fn; }, emit() {} },
    lookupListener: () => cleaner,
  };
  const { WorldCleanerService } = load(path.join(__dirname, 'src', 'services', 'services', 'worldCleanerService.ts'), {
    './clientListener': { ClientListener: class {} },
    '../../logging': { logError() {} },
    '../../extensions/objectReferenceEx': { ObjectReferenceEx: { getWorldOrCell: () => 0x3c, getPos: () => [0, 0, 0] } },
  });
  const cleaner = new WorldCleanerService(sp, controller);
  const change = cleaner.modWcProtection.bind(cleaner);
  cleaner.modWcProtection = (id, mod) => { w.wc.push([id, mod]); change(id, mod); };
  w.protection = () => cleaner.getWcProtection(KEPT);
  w.cleaner = cleaner;
  w.notes = () => sp.storage.worldCleanerRemoved;
  sp.Game.findRandomActor = () => w.forms[KEPT] || null;
  const stubs = {
    skyrimPlatform: sp,
    './spawnProcess': { SpawnProcess: function (app, pos, id) { w.spawnProcess.push(id); } },
    // The spawn log (Thornswood #1287) only reads; stood in so it writes nothing here.
    '../extensions/objectReferenceEx': { ObjectReferenceEx: { getWorldOrCell: function () { return 0x3c; }, getPos: function () { return [0, 0, 0]; }, dealWithRef: function () { } } },
    // The player's world or cell, read once a frame for every view (#6254).
    './playerCharacterDataHolder': { PlayerCharacterDataHolder: { getWorldOrCell: function () { return 0x3c; } } },
    '../services/spApiInteractor': { SpApiInteractor: { getControllerInstance: function () { return controller; } } },
  };
  if (realSpawn) {
    Object.assign(stubs['../extensions/objectReferenceEx'].ObjectReferenceEx, {
      getPos: ref => [ref.getPositionX(), ref.getPositionY(), ref.getPositionZ()],
      getDistance: (a, b) => Math.hypot(...a.map((x, i) => x - b[i])),
      getDistanceNoZ: (a, b) => Math.hypot(a[0] - b[0], a[1] - b[1]),
    });
    stubs['../sync/movementApply'] = load(path.join(__dirname, 'src', 'sync', 'movementApply.ts'), stubs);
    w.applyMovement = stubs['../sync/movementApply'].applyMovement;
    w.events = [];
    controller.emitter.emit = (event, value) => w.events.push([event, value]);
    stubs['./spawnProcess'] = load(path.join(__dirname, 'src', 'view', 'spawnProcess.ts'), stubs);
  }
  w.FormView = load(FORMVIEW, stubs).FormView;
  w.model = function () { return { refrId: WIRE, baseId: BASE, movement: { worldOrCell: 0x3c, pos: [1, 2, 3], rot: [0, 0, 0] }, numAppearanceChanges: 0 }; };
  w.runOnce = function () { w.once.splice(0).forEach(function (fn) { fn(); }); };
  return w;
}

function run(what, fn) {
  try { fn(); } catch (e) { fail++; console.log('FAIL  ' + what + ': ' + (e && e.stack || e)); }
}

run('kept NPC whose placed copy is loaded', function () {
  const w = rig();
  const placed = w.actor(KEPT, w.base);
  const view = new w.FormView(WIRE);
  view.update(w.model());
  yes('a kept NPC with its placed copy loaded makes no second reference (placeAtMe calls: ' + w.spawnedAt.length + ')', w.spawnedAt.length === 0);
  yes('the view takes the placed reference as its own', view.getLocalRefrId() === KEPT);
  yes('the placed reference is protected from the world cleaner', w.wc.some(function (x) { return x[0] === KEPT && x[1] === 1; }));
  yes('the placed reference goes through the spawn process (position, enable, settle)', w.spawnProcess.length === 1 && w.spawnProcess[0] === KEPT);
  view.update(w.model());
  yes('a second update keeps it, no respawn', w.spawnedAt.length === 0 && view.getLocalRefrId() === KEPT);

  view.destroy();
  yes('keeps protection until the deferred switch off', w.protection() === 1);
  w.runOnce();
  yes('and switches it off next frame before releasing it', placed.disabledFlag && w.protection() === 0);
  yes('and never deletes the plugin\'s reference', w.deleted.indexOf(KEPT) === -1);
});

run('destroyed and taken again in the same frame', function () {
  const w = rig();
  const placed = w.actor(KEPT, w.base);
  const view = new w.FormView(WIRE);
  view.update(w.model());
  view.destroy();
  view.refrId = 0;
  view.update(w.model());
  w.runOnce();
  yes('a reference taken again before the next frame is not switched off', placed.disabledFlag === false && view.getLocalRefrId() === KEPT);
  const plus = w.wc.filter(function (x) { return x[0] === KEPT && x[1] === 1; }).length;
  const minus = w.wc.filter(function (x) { return x[0] === KEPT && x[1] === -1; }).length;
  yes('its protection balances to one (+' + plus + ' -' + minus + ')', plus - minus === 1);
});

// #10617. The loading screen destroys the old view. The first client
// update runs the cleaner before deferred callbacks from the previous one.
run('a driver in the interval between two different views', function () {
  const w = rig();
  const placed = w.actor(KEPT, w.base);
  const leaving = new w.FormView(WIRE);
  leaving.update(w.model());
  leaving.destroy();
  w.clean();
  const returning = new w.FormView(WIRE);
  returning.update(w.model());
  w.runOnce();
  yes('the cleaner never took the driver during the handoff', !w.notes() && !w.deleted.length);
  yes('the old view cannot hide a driver taken by its replacement',
      !placed.disabledFlag && w.disabled.length === 0 && w.protection() === 1 && returning.getLocalRefrId() === KEPT);
  returning.destroy();
  w.runOnce();
  yes('only the final view hides the driver and releases protection once',
      placed.disabledFlag && w.disabled.length === 1 && w.protection() === 0);
});

run('a missing actor during a loading screen', function () {
  const w = rig();
  w.actor(KEPT, w.base);
  const view = new w.FormView(WIRE);
  view.update(w.model());
  view.destroy();
  delete w.forms[KEPT];
  w.runOnce();
  yes('a missing driver leaves no protection or deletes', w.protection() === 0 && !w.deleted.length);
});

run('two departing views, no replacement', function () {
  const w = rig();
  w.actor(KEPT, w.base);
  const one = new w.FormView(WIRE), two = new w.FormView(WIRE);
  one.update(w.model()); two.update(w.model());
  one.destroy(); two.destroy();
  w.runOnce();
  yes('two departing views switch the placed driver off once', w.disabled.length === 1 && w.protection() === 0);
});

run('placed copy not usable', function () {
  const w = rig();
  const view = new w.FormView(WIRE);
  view.update(w.model());
  yes('no placed copy loaded: spawns one as before', w.spawnedAt.length === 1 && view.getLocalRefrId() === w.spawnedAt[0]);

  const w2 = rig();
  const p2 = w2.actor(KEPT, w2.base);
  p2.deletedFlag = true;
  const v2 = new w2.FormView(WIRE);
  v2.update(w2.model());
  yes('placed copy already cleaned (deleted): spawns as before', w2.spawnedAt.length === 1);

  const w3 = rig();
  w3.actor(KEPT, { getFormID: function () { return 0x999; }, getType: function () { return NPC; } });
  const v3 = new w3.FormView(WIRE);
  v3.update(w3.model());
  yes('placed copy of another base (leveled): spawns as before', w3.spawnedAt.length === 1);
});

// Thornswood #8886. Thornswood's last plugin switches every kept actor off, so
// the placed copy a kept NPC's view finds is disabled. It is taken all the same
// (SpawnProcess moves it to the server's position and switches it on), and no
// second copy is spawned.
run('placed copy switched off in its plugin', function () {
  const w = rig();
  const placed = w.actor(KEPT, w.base);
  placed.disabledFlag = true;
  const view = new w.FormView(WIRE);
  view.update(w.model());
  yes('a disabled placed copy is taken, not spawned again', w.spawnedAt.length === 0 && view.getLocalRefrId() === KEPT);
  yes('the taken copy goes through the spawn process, which switches it on',
    w.spawnProcess.length === 1 && w.spawnProcess[0] === KEPT);
  yes('findKeptPlacedRef takes a disabled placed copy', w.FormView.findKeptPlacedRef(WIRE, w.base) === placed);
});

run('ids that are not kept NPCs', function () {
  const w = rig();
  const F = w.FormView;
  yes('findKeptPlacedRef exists', typeof F.findKeptPlacedRef === 'function');
  w.actor(KEPT, w.base);
  yes('a 0xff... id (spawned player or NPC) never adopts', F.findKeptPlacedRef(0xff000a01, w.base) === null);
  yes('a bare placed id (no offset) never adopts', F.findKeptPlacedRef(KEPT, w.base) === null);
  yes('the player (0x14 + offset) never adopts', F.findKeptPlacedRef(0x14 + 0x100000000, w.base) === null);
  yes('the kept NPC id adopts its placed copy', F.findKeptPlacedRef(WIRE, w.base) === w.forms[KEPT]);
});

// The game can finish a native operation after the view has gone away.
// Exercise the actual spawn and cleanup code with control over that one step.
async function handoffs() {
  const flush = () => new Promise(resolve => setImmediate(resolve));
  // #11207. Remove the streamed horse before either end of the native
  // relationship has detached. Its view no longer exists at this point.
  {
    const w = rig();
    const view = new w.FormView(WIRE);
    view.update(w.model());
    const id = view.getLocalRefrId(), horse = w.forms[id];
    const link = { rider: 0x14, camera: true };
    w.links.set(id, link);
    w.links.set(0x14, { horse: id });
    let finish;
    horse.delete = () => new Promise(resolve => { w.deleted.push(id); finish = resolve; });
    view.destroy(); w.runOnce();
    const owns = () => w.cleaner.getWcProtection(id);
    yes('a streamed-out horse is still protected and the rider gets off',
      w.getOff.length === 1 && !w.deleted.length && owns() === 1);
    link.rider = 0;
    w.links.delete(0x14);
    for (let i = 0; i < 60; ++i) w.runOnce();
    yes('a slow horse camera still owns the reference', !w.deleted.length && owns() === 1);
    link.camera = false;
    link.transitioning = true;
    w.runOnce();
    yes('a native attachment in transition stays alive', !w.deleted.length && owns() === 1);
    link.transitioning = false;
    w.runOnce(); w.runOnce();
    yes('only one deletion starts and owns its protection while latent', w.deleted.length === 1 && owns() === 1);
    finish(); await flush();
    yes('a completed deletion releases its protection', owns() === 0 && !w.once.length);
  }
  {
    const w = rig();
    const horse = w.actor(KEPT, w.base);
    const view = new w.FormView(WIRE);
    view.update(w.model());
    w.links.set(KEPT, { camera: true });
    view.destroy(); w.runOnce(); w.clean();
    yes('an adopted mount stays enabled until the camera releases it',
      !horse.disabledFlag && w.protection() === 1);
    w.links.clear(); w.runOnce(); await flush();
    yes('afterwards the placed horse is disabled but never deleted',
      horse.disabledFlag && w.protection() === 0 && !w.deleted.length);
  }
  {
    const w = rig();
    const horse = w.actor(KEPT, w.base);
    w.links.set(KEPT, { camera: true });
    w.clean();
    yes('an unmanaged horse in the camera is left alone',
      !horse.disabledFlag && !w.deleted.length && !w.notes());
    w.links.clear();
    let complete;
    horse.disable = () => new Promise(resolve => { complete = resolve; });
    w.clean();
    w.links.set(KEPT, { rider: 0x14 });
    if (complete) complete();
    await flush();
    yes('a rider appearing during the cleaner disable prevents deletion', !!complete && !w.deleted.length);
  }
  {
    const w = rig();
    const view = new w.FormView(WIRE);
    view.update(w.model());
    const id = view.getLocalRefrId();
    w.links.set(id, { camera: true });
    view.destroy(); w.runOnce();
    w.gameLoad();
    w.links.clear(); w.actor(id, w.base);
    w.runOnce(); await flush();
    yes('loading another save cancels retirement of a reused ID',
      !w.deleted.length && w.cleaner.getWcProtection(id) === 0 && !w.once.length);
  }
  {
    const w = rig();
    const horse = w.actor(KEPT, w.base);
    let done;
    horse.disable = () => new Promise(resolve => { done = resolve; });
    w.clean(); w.gameLoad();
    const next = w.actor(KEPT, w.base);
    done(); await flush();
    yes('finishing an old disable preserves a new save using the same ID', !next.deletedFlag);
  }
  {
    const w = rig();
    const view = new w.FormView(WIRE);
    view.update(w.model());
    const id = view.getLocalRefrId();
    const player = w.forms[0x14];
    const link = { horse: id };
    w.links.set(0x14, link); w.links.set(id, { rider: 0x14 });
    let calls = 0;
    player.dismount = () => { ++calls; throw Error('native dismount was refused'); };
    view.destroy(); w.runOnce();
    yes('a thrown dismount cannot remove the active horse or consume a second request',
      w.cleaner.mountBusy(0x14, true) && calls === 1 &&
      !w.deleted.length && w.cleaner.getWcProtection(id) === 1);
    link.horse = id + 1;
    w.cleaner.dismounts.clear();
    w.runOnce();
    yes('the old horse cannot dismount the rider from a new horse', calls === 1);
    w.links.delete(id);
    w.runOnce(); await flush();
    yes('old horse retires after its own stale link clears',
      w.deleted.length === 1 && w.deleted[0] === id && w.cleaner.getWcProtection(id) === 0);
  }
  {
    const w = rig();
    const view = new w.FormView(WIRE);
    view.update(w.model());
    const id = view.getLocalRefrId();
    w.forms[id].delete = () => Promise.reject(new Error('actor already unloaded'));
    view.destroy(); w.runOnce(); await flush();
    yes('a failed deletion releases the view and its pending operation',
      w.cleaner.getWcProtection(id) === 0 && !w.cleaner.pending.has(id));
  }
  // #8934. Bjorlam on 22 Dec: the placed actor is in his own linked driver
  // seat with CartDriverOnCart running. Even a move to exactly his current
  // position asks Skyrim to translate him independently from that seat.
  {
    const w = rig(true);
    const actor = w.actor(KEPT, w.base);
    const writes = [];
    const seat = { getFormID: () => 0x250bbf6a, getBaseObject: () => ({ getFormID: () => 0x103442 }) };
    const model = w.model();
    model.serverNpcHealth = model.isHostedByOther = true;
    const m = Object.assign(model.movement, {
      runMode: 'Standing', speed: 0, direction: 0, isInJumpState: false, isDead: false,
      isBlocking: false, isSneaking: false, isWeapDrawn: false,
    });
    let seated = false, blocked = false, resets = 0;
    Object.assign(actor, {
      getLinkedRef: keyword => keyword === null ? seat : null,
      getCurrentPackage: () => ({ getFormID: () => 0x72a09 }),
      getFurnitureReference: () => seated ? { ...seat } : null,
      getSitState: () => seated ? 3 : 0,
      is3DLoaded: () => true, getActorValue: () => 0, getAngleZ: () => 0,
      setHeadTracking() {}, blockActivation: value => { blocked = value; },
      isSprinting: () => false, getAnimationVariableBool: () => false,
      isSneaking: () => false, isWeaponDrawn: () => false,
      async setPosition() { if (seated) writes.push('setPosition'); },
      async enable() {}, async resurrect() { ++resets; seated = true; },
      translateTo() { writes.push('translateTo'); },
      keepOffsetFromActor() { writes.push('keepOffset'); },
      clearKeepOffsetFromActor() { writes.push('clear'); },
    });
    const view = new w.FormView(WIRE);
    view.update(model);
    await flush();
    yes('the placed driver is ready without moving him after his package seats him: ' + writes,
      seated && view.ready && !writes.length && !w.spawnedAt.length);
    writes.length = 0;
    const sync = () => w.applyMovement(actor, m, false, false, true, view.adoption);
    sync(); sync();
    yes('the first movement and the next two-second sync leave the seated pose alone: ' + writes,
      !writes.length);
    yes('the seated driver still gets activation and death handling',
      blocked && w.events.filter(([name]) => name === 'applyDeathStateEvent').length === 2);

    function ordinary(label, change) {
      writes.length = 0;
      const before = { ...actor };
      Object.assign(actor, change);
      sync();
      yes(label, writes.join() === 'translateTo,keepOffset');
      Object.assign(actor, before);
    }
    ordinary('a different furniture instance still receives movement', {
      getFurnitureReference: () => ({ getFormID: () => seat.getFormID() + 1 }),
    });
    ordinary('a different package still receives movement', { getCurrentPackage: () => null });
    ordinary('a missing linked seat still receives movement', { getLinkedRef: () => null });
    ordinary('a linked passenger seat still receives movement', {
      getLinkedRef: () => ({ ...seat, getBaseObject: () => ({ getFormID: () => 0x250a7b37 }) }),
    });
    ordinary('a spawned copy has no placed seat authority', { getFormID: () => 0xff000101 });
    writes.length = 0;
    w.applyMovement(actor, m, false, false, false);
    yes('another person still receives movement', writes.join() === 'translateTo,keepOffset');
    seated = false;
    writes.length = 0;
    sync();
    yes('getting out of the seat resumes normal standing movement', writes.join() === 'keepOffset');
    seated = true;
    writes.length = 0;
    sync(); sync();
    yes('the driver releases his standing offset only once on taking the seat', writes.join() === 'clear');

    writes.length = 0;
    w.applyMovement(actor, { ...m, speed: 100, runMode: 'Walking' }, false, false, true, view.adoption);
    yes('a real move from the server still takes precedence', writes.join() === 'translateTo,keepOffset');
    sync();
    writes.length = 0;
    // Serialize behind a pending operation as during a real view handoff.
    w.cleaner.runPlaced(KEPT, () => Promise.resolve());
    view.destroy();
    const next = new w.FormView(WIRE);
    next.update(model);
    w.runOnce();
    await flush();
    yes('a new view keeps a live seated driver attached, without another reset or move',
      next.ready && resets === 1 && !writes.length && w.protection() === 1);
  }
  function driver(hold) {
    const w = rig(true);
    const actor = w.actor(KEPT, w.base);
    const events = [];
    let finish;
    function dispatch(name, apply) {
      events.push(name);
      if (name !== hold) { apply(); return Promise.resolve(); }
      hold = '';
      return new Promise((resolve, reject) => {
        finish = fail => { if (fail) reject(new Error('lost actor')); else { apply(); resolve(); } };
      });
    }
    let moves = 0;
    actor.setPosition = x => dispatch(++moves === 1 ? 'move' : 'settle', () => { actor.x = x; });
    actor.enable = () => dispatch('enable', () => { actor.disabledFlag = false; });
    actor.resurrect = () => dispatch('reset', () => { actor.x = 0; });
    actor.disable = () => dispatch('hide', actor.disableNoWait);
    const show = (x, view = new w.FormView(WIRE)) => {
      const model = w.model();
      model.movement.pos[0] = x;
      view.update(model);
      return view;
    };
    return { w, actor, show, events, release: fail => finish(fail) };
  }

  {
    const { w, show, release } = driver('move');
    const first = show(10);
    const other = KEPT + 1;
    let secondMoved = false;
    w.cleaner.runPlaced(other, () => { secondMoved = true; });
    yes('another placed ID moves while the first waits', secondMoved && !first.ready);
    release();
    await flush();
    yes('the pending move clears on completion', first.ready && !w.cleaner.pending.has(KEPT));
  }

  {
    const { w, actor, show, release, events } = driver('move');
    const first = show(11);
    first.destroy();
    const second = show(12);
    second.destroy();
    const third = show(13);
    w.runOnce();
    release();
    await flush();
    yes('a queued view that went away never spawns',
      !first.ready && !second.ready && third.ready && actor.x === 13 &&
      events.filter(step => step === 'enable').length === 1 && w.protection() === 1);
  }

  {
    const { w, show, release } = driver('enable');
    const first = show(14);
    await flush();
    first.destroy();
    w.runOnce();
    delete w.forms[KEPT];
    release();
    await flush();
    yes('the actor unloaded while an enable was pending',
      !first.ready && w.protection() === 0 && !w.cleaner.pending.has(KEPT));
  }

  {
    const { w, show, release } = driver('hide');
    const first = show(15);
    await flush();
    first.destroy();
    w.runOnce();
    release(true);
    await flush();
    yes('a failed final disable does not leak an owner',
      w.protection() === 0 && !w.cleaner.pending.has(KEPT));
  }

  for (const stage of ['move', 'enable', 'reset', 'settle']) {
    const { w, actor, show, events, release } = driver(stage);
    const view = show(1);
    await flush();
    view.destroy();
    w.runOnce();
    w.clean();
    yes(stage + ' still in progress keeps the driver protected',
      w.protection() === 1 && !w.notes() && w.disabled.length === 0);
    release();
    await flush();
    w.clean();
    yes(stage + ' finishing after departure cannot bring the driver back',
      !view.ready && actor.disabledFlag && w.protection() === 0 && !w.deleted.length && !w.notes());
    yes(stage + ' no further spawn steps ran for a released view',
      events.slice(events.indexOf(stage) + 1).join() === 'hide');
  }

  for (const reuse of [false, true]) {
    const { w, actor, show, release } = driver('move');
    const one = show(1);
    one.destroy();
    if (reuse) one.refrId = 0; // A cell transition clears it straight after destroy().
    const two = show(2, reuse ? one : undefined);
    w.runOnce();
    await flush();
    yes('the returning view waits for the first move (reuse ' + reuse + ')', !two.ready);
    release();
    await flush();
    yes('only the returning view sets the final position (reuse ' + reuse + ')',
      two.ready && (reuse || !one.ready) && actor.x === 2 && !actor.disabledFlag &&
      w.protection() === 1 && !w.disabled.length);
  }

  {
    const { w, actor, show, release, events } = driver('hide');
    w.clean();
    w.clean();
    const view = show(5);
    await flush();
    yes('no second cleaner pass or spawn during the pending hide',
      events.join() === 'hide' && w.protection() === 1 && !view.ready);
    release();
    await flush();
    yes('the driver is visible after a cleaner disable that started first',
      view.ready && !actor.disabledFlag && !w.deleted.length && actor.x === 5);
  }

  {
    const { w, actor, show, release } = driver('hide');
    show(6).destroy();
    w.runOnce();
    await flush();
    const view = show(7);
    await flush();
    yes('a returning driver waits for the last view to finish hiding it', !view.ready);
    release();
    await flush();
    yes('a delayed final hide cannot hide the new view',
      view.ready && !actor.disabledFlag && w.protection() === 1 && actor.x === 7);
  }

  {
    const { w, show, release } = driver('move');
    show(3).destroy();
    w.runOnce();
    release(true);
    await flush();
    yes('a rejected native move releases the retiring view', w.protection() === 0);
    const view = show(4);
    await flush();
    yes('a failed operation does not block the next owner', view.ready && w.protection() === 1);
  }
}

handoffs().catch(e => { fail++; console.log('FAIL  handoffs: ' + (e.stack || e)); }).then(() => {
  console.log('');
  console.log(pass + ' passed, ' + fail + ' failed');
  process.exit(fail ? 1 : 0);
});
