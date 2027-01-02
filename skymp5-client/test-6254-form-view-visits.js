// test-6254-form-view-visits.js
//
//     node skymp5-client/test-6254-form-view-visits.js
//
// Thornswood #6254. WorldView updated the view of every form it knew on
// every frame (FormViewArray.updateAll -> FormView.update), changed or not.
// For a settled NPC that is a dozen calls into the game a frame which find
// nothing to do: the player's world or cell read again for each view, the
// reference looked up and its base read twice to see that it is still the
// same one, the open state asked of an actor (which has none) every 133 ms,
// and so on. Alduinak RP measured about 60,000 calls a second in a busy
// scene on the same upstream code, and about 3,000 once only changed forms
// were updated.
//
// The fix: RemoteServer counts every write to a form (FormModel.numChanges),
// and a view is updated only when that moved, when its last update left
// something to finish, when it moves with this game rather than the server
// (a person's face and name over the head, the crosshair, a gamemode
// neighbour script, hosting), or when one of its own clocks is due
// (FormView.wants). The player's world or cell is read once a frame.
//
// WHAT THIS RUNS. The real formViewArray.ts, formView.ts, nameTag.ts, worldViewMisc.ts
// and modelApplyUtils.ts with their TypeScript types taken off, over a stand-in
// skyrimPlatform that counts every call into the game: every function of
// Game, ObjectReference, Actor, NetImmerse, TESModPlatform and the text
// functions, and every method of a reference, form, world or cell. A busy
// scene at 30 frames a second: 150 NPCs, 40 doors, 20 dropped items and 10
// people, settled for 2 s, then measured for 10 s with nothing changing.
//
// Run it against the code before the change with FORMVIEW=<that file> and
// FORMVIEWARRAY=<that file>: the visit and call counts fail there and it
// prints the numbers it measured.
//
// Thornswood #8486: the same clocks leave a note when the game's state is
// not what the view last set (noteViewCorrection), and never for the
// server's own changes.
//
// It also reads remoteServer.ts: every handler that writes to a form calls
// this.changed(form), or the view would not see the write.
'use strict';

const fs = require('fs');
const path = require('path');
const { isDeepStrictEqual } = require('node:util');

const ROOT = __dirname;
const FORMVIEW = process.env.FORMVIEW || path.join(ROOT, 'src', 'view', 'formView.ts');
const FORMVIEWARRAY = process.env.FORMVIEWARRAY || path.join(ROOT, 'src', 'view', 'formViewArray.ts');
const MODELAPPLY = path.join(ROOT, 'src', 'view', 'modelApplyUtils.ts');
const REMOTESERVER = path.join(ROOT, 'src', 'services', 'services', 'remoteServer.ts');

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

const FT = { Activator: 24, Container: 28, Door: 29, Furniture: 40, NPC: 43, Misc: 32, Tree: 38, Flora: 39 };
const WORLD = 0x3c;
const NPC_BASE = 0x00013bbd;
const PERSON_BASE = 0x00000007;
const ITEM_BASE = 0x0000000f;
const DOOR_BASE = 0x00031897;
const FPS = 30;

// --------------------------------------------------------------- the rig

function rig({ realMovement = false, storage = { hosted: [] } } = {}) {
  const w = {
    calls: 0, byName: {}, now: 1000000, crosshair: 0, storage,
    forms: {}, nextLocal: 0xff100000, once: [], visits: {}, moves: {}, outfits: {}, anims: {},
    opens: {}, animsOff: {}, neighbour: 0, deleted: [], asked: [], lookups: 0, inspected: 0,
    texts: new Map(), nextText: 0,
  };
  function count(name) { w.calls++; w.byName[name] = (w.byName[name] || 0) + 1; }
  // Every function of obj counts as one call into the game.
  function game(prefix, obj) {
    const out = {};
    Object.keys(obj).forEach(function (k) {
      const v = obj[k];
      out[k] = typeof v === 'function' ? function () { count(prefix + k); return v.apply(out, arguments); } : v;
    });
    return out;
  }
  const worldSpace = game('World.', { getFormID: function () { return WORLD; } });
  function base(id, type) {
    return game('Form.', { getFormID: function () { return id; }, getType: function () { return type; }, setName: function () { } });
  }
  const bases = {};
  [[NPC_BASE, FT.NPC], [PERSON_BASE, FT.NPC], [ITEM_BASE, FT.Misc], [DOOR_BASE, FT.Door]].forEach(function (b) {
    bases[b[0]] = base(b[0], b[1]);
    w.forms[b[0]] = bases[b[0]];
  });
  function reference(id, b) {
    const state = { disabled: false, open: 0, harvested: false, loaded: true, pos: [0, 0, 0] };
    const r = game('Ref.', {
      getFormID: function () { return id; },
      getBaseObject: function () { return b; },
      getWorldSpace: function () { return worldSpace; },
      getParentCell: function () { return null; },
      getPositionX: function () { return state.pos[0]; },
      getPositionY: function () { return state.pos[1]; },
      getPositionZ: function () { return state.pos[2]; },
      is3DLoaded: function () { return state.loaded; },
      isDisabled: function () { return state.disabled; },
      isDeleted: function () { return false; },
      isHarvested: function () { return state.harvested; },
      setHarvested: function (v) { state.harvested = v; },
      enable: function () { state.disabled = false; return Promise.resolve(); },
      disable: function () { state.disabled = true; return Promise.resolve(); },
      disableNoWait: function () { state.disabled = true; },
      enableNoWait: function () { state.disabled = false; },
      delete: function () { w.deleted.push(id); delete w.forms[id]; },
      isLocked: function () { return !!state.locked; },
      lock: function (value) { state.locked = value; },
      getLockLevel: function () { return state.level; },
      setLockLevel: function (value) { state.level = value; },
      getOpenState: function () { return state.open; },
      setOpen: function (v) { w.opens[id] = (w.opens[id] || 0) + 1; state.open = v ? 1 : 3; },
      setAngle: function () { }, setDisplayName: function () { }, setActorValue: function () { },
      startDeferredKill: function () { }, getRace: function () { return null; },
      clearKeepOffsetFromActor: function () { }, queueNiNodeUpdate: function () { },
      getDistance: function () { return w.distance ?? 100; }, hasLOS: function () { return true; },
      getDisplayName: function () { return 'A'; }, setActorOwner: function () { },
      placeAtMe: function (pb) { const nid = w.nextLocal++; return reference(nid, pb); },
      getAnimationVariableBool: function () { return false; },
      wornHasKeyword: function () { return false; },
    });
    r.actor = b && b.getType() === FT.NPC;
    r.state = state;
    w.forms[id] = r;
    return r;
  }
  w.reference = reference;
  const player = reference(0x14, bases[PERSON_BASE]);
  const sp = {
    once: function (ev, fn) { w.once.push(fn); return {}; },
    printConsole: function () { },
    storage: w.storage,
    FormType: FT,
    Game: game('Game.', {
      getPlayer: function () { return player; },
      getFormEx: function (id) { return w.forms[id] || null; },
      getForm: function (id) { return w.forms[id] || null; },
      findClosestActor: function () { return null; },
    }),
    ObjectReference: game('ObjectReference.', { from: function (f) { return f || null; } }),
    Actor: game('Actor.', { from: function (f) { return f && f.actor ? f : null; } }),
    ActorBase: game('ActorBase.', { from: function (f) { return f || null; } }),
    Keyword: game('Keyword.', { getKeyword: function () { return null; } }),
    TESModPlatform: game('TESModPlatform.', { setWeaponDrawnMode: function () { }, moveRefrToPosition: function () { } }),
    NetImmerse: game('NetImmerse.', {
      getNodeWorldPositionX: function (r) { return r.state.pos[0]; },
      getNodeWorldPositionY: function (r) { return r.state.pos[1]; },
      getNodeWorldPositionZ: function (r) { return r.state.pos[2]; },
    }),
    Utility: game('Utility.', { getINIInt: function () { return 1000; }, wait: function () { return new Promise(function () { }); } }),
    worldPointToScreenPoint: function (point) {
      count('worldPointToScreenPoint');
      if (w.projected) w.projected.push(point.slice());
      return [[w.cameraX ?? 0.5, w.cameraY ?? 0.5, w.cameraDepth ?? 0.5]];
    },
    createText: function (x, y) {
      count('createText');
      w.texts.set(++w.nextText, { x, y });
      return w.nextText;
    },
    setTextPos: function (id, x, y) {
      count('setTextPos');
      Object.assign(w.texts.get(id), { x, y });
    },
    setTextSize: function (id, size) { count('setTextSize'); w.texts.get(id).size = size; },
    setTextString: function () { count('setTextString'); },
    destroyText: function (id) { count('destroyText'); w.texts.delete(id); },
  };
  w.player = player;

  function GamemodeUpdateService() { }
  function WorldCleanerService() { }
  const gamemode = {
    setFormViewArray: function () { }, setI: function () { },
    updateNeighbor: function (refr, model) { if (model.burn !== undefined) { w.neighbour++; } },
    hasNeighborWork: function (model) { return model.burn !== undefined; },
  };
  const cleaner = {
    modWcProtection: function () { },
    retireView: function (id, remove) { sp.once('update', remove); },
  };
  const controller = {
    lookupListener: function (k) { return k === GamemodeUpdateService ? gamemode : cleaner; },
    emitter: { emit: function () { } },
  };
  const holder = {
    getWorldOrCell: function () { return WORLD; },
    getCrosshairRefId: function () { return w.crosshair; },
    isInJumpState: function () { return !!w.jumping; },
  };
  const common = {
    '../extensions/objectReferenceEx': {
      ObjectReferenceEx: {
        // The real one: getWorldSpace, then getFormID, on the player.
        getWorldOrCell: function (self) { const ws = self.getWorldSpace(); return ws ? ws.getFormID() : 0; },
        getPos: function () { return [0, 0, 0]; },
        dealWithRef: function (refr) { refr.getFormID(); },
      },
    },
    skyrimPlatform: sp,
    '../logging': { logTrace: function () { }, logError: function () { } },
    '../sync/inventory': { applyInventory: function () { }, getInventory: function () { return { entries: [] }; } },
    // Thornswood #9062. The locks are test-lock-sync.js's.
    './serverLocks': { ServerLocks: { set: function () { }, get: function () { return undefined; }, notePlaced: function () { }, setLatch: function () { }, latched: function () { return false; } } },
  };
  const ModelApplyUtils = load(MODELAPPLY, common).ModelApplyUtils;
  const stubs = Object.assign({}, common, {
    '../sync/animation': {
      setDefaultAnimsDisabled: function (id, off) { w.animsOff[id] = off; },
      applyAnimation: function (refr) { const id = refr.getFormID(); w.anims[id] = (w.anims[id] || 0) + 1; },
    },
    '../sync/equipment': {
      isBadMenuShown: function () { return false; },
      applyEquipment: function (ac) { const id = ac.getFormID(); w.outfits[id] = (w.outfits[id] || 0) + 1; return true; },
      wornList: function () { return ''; },
    },
    '../sync/movementApply': {
      // Puts the reference where the server has it, as the real one does.
      applyMovement: function (refr, m) {
        const id = refr.getFormID(); w.moves[id] = (w.moves[id] || 0) + 1;
        if (refr.state && m && m.pos) {
          const from = refr.state.pos;
          refr.state.pos = m.pos.slice();
          return from;
        }
      },
    },
    '../sync/movementGet': { getMovement: function () { return { worldOrCell: WORLD }; } },
    '../lib/errors': { RespawnNeededError: function RespawnNeededError() { } },
    './spawnProcess': { SpawnProcess: function (app, pos, id, done) {
      if (w.pendingSpawns) w.pendingSpawns.push(done);
      else done();
    } },
    './playerCharacterDataHolder': { PlayerCharacterDataHolder: holder },
    './hostAttempts': { lastTryHost: {}, tryHost: id => w.asked.push(id) },
    './modelApplyUtils': { ModelApplyUtils: ModelApplyUtils },
    '../services/spApiInteractor': { SpApiInteractor: { getControllerInstance: function () { return controller; } } },
    '../services/services/worldCleanerService': { WorldCleanerService: WorldCleanerService },
    '../services/services/gamemodeUpdateService': { GamemodeUpdateService: GamemodeUpdateService },
  });
  if (realMovement) {
    const RemoteServer = class {};
    const lookup = controller.lookupListener;
    const remote = { getMyRemoteRefrId: () => 0xff000111, currentMountForView: () => w.mount };
    controller.lookupListener = k => k === RemoteServer ? remote : lookup(k);
    stubs['../services/services/remoteServer'] = { RemoteServer };
    cleaner.runPlaced = (_id, run) => run();
    Object.assign(stubs['../extensions/objectReferenceEx'].ObjectReferenceEx, {
      getPos: ref => [ref.getPositionX(), ref.getPositionY(), ref.getPositionZ()],
      getDistance: (a, b) => Math.hypot(...a.map((v, i) => v - b[i])),
      getDistanceNoZ: (a, b) => Math.hypot(a[0] - b[0], a[1] - b[1]),
    });
    stubs['../sync/movementApply'] = load(path.join(ROOT, 'src', 'sync', 'movementApply.ts'), stubs);
  }
  // The old stand-in used a dictionary. In the client each reverse lookup
  // runs through WorldView's regular views, never its diagnostic clones.
  stubs['./worldViewMisc'] = load(path.join(ROOT, 'src', 'view', 'worldViewMisc.ts'), stubs);
  w.remoteOf = stubs['./worldViewMisc'].localIdToRemoteId;
  // The real name over a head (Thornswood #9832), over the same game.
  stubs['./screenResolution'] = load(path.join(ROOT, 'src', 'view', 'screenResolution.ts'), stubs);
  stubs['./nameTag'] = load(path.join(ROOT, 'src', 'view', 'nameTag.ts'), stubs);
  stubs['../extensions/formTypeEx'] = load(path.join(ROOT, 'src', 'extensions', 'formTypeEx.ts'), stubs);
  const formViewModule = load(FORMVIEW, stubs);
  const FormView = formViewModule.FormView;
  // Count every update of every view.
  const realUpdate = FormView.prototype.update;
  FormView.prototype.update = function (model) {
    w.visits[model.refrId] = (w.visits[model.refrId] || 0) + 1;
    return realUpdate.call(this, model);
  };
  stubs['./formView'] = formViewModule;
  const FormViewArray = load(FORMVIEWARRAY, stubs).FormViewArray;
  w.views = new FormViewArray();
  // Count IDs examined by the reverse search, excluding direct reads such
  // as localOf(). These are JavaScript calls, separate from the engine count.
  let searching = false;
  const localId = FormView.prototype.getLocalRefrId;
  FormView.prototype.getLocalRefrId = function () {
    if (searching) w.inspected++;
    return localId.call(this);
  };
  w.storage.view = {
    getRemoteRefrId(id) {
      w.lookups++;
      searching = true;
      try { return w.views.getRemoteRefrId(id); } finally { searching = false; }
    },
  };
  w.world = { forms: [], playerCharacterFormIdx: -1, playerCharacterRefrId: 0 };

  w.watchDoors = () => {
    const callbacks = {};
    const RemoteServer = class {};
    const lookup = controller.lookupListener;
    controller.lookupListener = k => k === RemoteServer ? { getWorldModel: () => w.world } : lookup(k);
    controller.on = (name, callback) => { callbacks[name] = callback; };
    controller.once = () => {};
    sp.Menu = { Main: 'Main', Map: 'Map' };
    sp.settings = { 'skymp5-client': {} };
    const { WorldView } = load(path.join(ROOT, 'src', 'view', 'worldView.ts'), Object.assign({}, stubs, {
      './formViewArray': { FormViewArray },
      './ownNameTag': { OwnNameTag: class { remove() {} } },
      '../services/services/clientListener': { ClientListener: class {} },
      '../services/services/remoteServer': { RemoteServer },
    }));
    const view = new WorldView(sp, controller);
    view.setFormViewUpdateAllowed(true);
    w.views = view.getFormViews();
    w.fire = (name, event) => {
      const saved = Date.now;
      Date.now = () => Math.round(w.now);
      try { callbacks[name]?.(event); } finally { Date.now = saved; }
    };
    return view;
  };

  // A frame, as WorldView.updateWorld runs it.
  w.frame = function () {
    w.now += 1000 / FPS;
    const realNow = Date.now;
    Date.now = function () { return Math.round(w.now); };
    try {
      w.once.splice(0).forEach(function (fn) { fn(); });
      w.views.resize(w.world.forms.length);
      w.views.updateAll(w.world, false, false);
      if (w.clones) w.clones.updateAll(w.world, false, true);
    } finally {
      Date.now = realNow;
    }
  };
  w.frames = function (seconds) { for (let i = 0; i < Math.round(seconds * FPS); i++) { w.frame(); } };
  // What RemoteServer does on a write (#6254): one more change.
  w.changed = function (form) { form.numChanges = (form.numChanges || 0) + 1; };
  w.localOf = function (i) { const v = w.views.getNthFormView(i); return v ? v.getLocalRefrId() : 0; };
  return w;
}

function scene(w) {
  const f = w.world.forms;
  let remote = 0xff000100;
  const add = function (form) { form.idx = f.length; form.numChanges = 1; f.push(form); return f.length - 1; };
  const moving = function () {
    return { worldOrCell: WORLD, pos: [0, 0, 0], rot: [0, 0, 0], isWeapDrawn: false };
  };
  const s = { npcs: [], doors: [], items: [], people: [] };
  for (let i = 0; i < 150; i++) {
    s.npcs.push(add({
      refrId: remote++, baseId: NPC_BASE, movement: moving(), numMovementChanges: 1, isHostedByOther: true,
      equipment: { numChanges: 1, inv: { entries: [] } }, animation: { animEventName: 'IdleStop', numChanges: 1 },
    }));
  }
  for (let i = 0; i < 40; i++) {
    const id = 0x00020000 + i;
    w.reference(id, w.forms[DOOR_BASE]);
    s.doors.push(add({ refrId: id, baseId: DOOR_BASE, isOpen: false }));
  }
  for (let i = 0; i < 20; i++) {
    // RemoteServer starts an item with its spawn position and no moves yet.
    s.items.push(add({ refrId: remote++, baseId: ITEM_BASE, movement: moving(), numMovementChanges: 0 }));
  }
  for (let i = 0; i < 10; i++) {
    s.people.push(add({
      refrId: remote++, baseId: PERSON_BASE, movement: moving(), numMovementChanges: 1, isHostedByOther: true,
      appearance: { name: 'Person ' + i }, numAppearanceChanges: 1, equipment: { numChanges: 1, inv: { entries: [] } },
    }));
  }
  return s;
}

function sum(w, list) {
  return list.reduce(function (a, i) { return a + (w.visits[w.world.forms[i].refrId] || 0); }, 0);
}

function run(what, fn) {
  try { fn(); } catch (e) { fail++; console.log('FAIL  ' + what + ': ' + (e && e.stack || e)); }
}

// ------------------------------------------------------- the busy scene

run('a busy scene with nothing changing', function () {
  const w = rig();
  const s = scene(w);
  w.frames(2);
  const spawned = s.npcs.concat(s.items, s.people).every(function (i) { return w.localOf(i) >= 0xff100000; });
  yes('every NPC, item and person in the scene is spawned and drawn', spawned);
  yes('a dropped item takes its initial position even with no movement packets',
    s.items.every(i => w.moves[w.localOf(i)] === 1));

  w.calls = 0; w.byName = {}; w.visits = {};
  w.frames(10);
  const perSecond = Math.round(w.calls / 10);
  const top = Object.keys(w.byName).sort(function (a, b) { return w.byName[b] - w.byName[a]; }).slice(0, 6)
    .map(function (k) { return k + ' ' + Math.round(w.byName[k] / 10); }).join(', ');
  console.log('      calls into the game a second, 220 forms at 30 frames a second: ' + perSecond + ' (' + top + ')');
  const npcVisits = sum(w, s.npcs) / s.npcs.length / 10;
  const itemVisits = sum(w, s.items) / s.items.length / 10;
  const doorVisits = sum(w, s.doors) / s.doors.length / 10;
  const peopleVisits = sum(w, s.people) / s.people.length / 10;
  console.log('      updates a second for each view: NPC ' + npcVisits.toFixed(1) + ', item ' + itemVisits.toFixed(1) +
    ', door ' + doorVisits.toFixed(1) + ', person ' + peopleVisits.toFixed(1));
  yes('an unchanged NPC is updated at most twice a second (was 30, every frame): ' + npcVisits.toFixed(1), npcVisits <= 2);
  yes('checking an unchanged dropped item needs no full updates', itemVisits === 0);
  yes('checking an unchanged door needs no full updates', doorVisits === 0);
  yes('an unchanged person is updated at most twice a second: ' + peopleVisits.toFixed(1), peopleVisits <= 2);
  const heads = s.people.length * FPS * 10;
  yes('each face and name follow the camera with one head reading per person per frame',
    ['X', 'Y', 'Z'].every(axis => w.byName['NetImmerse.getNodeWorldPosition' + axis] === heads) &&
    w.byName.worldPointToScreenPoint === 2 * heads);
  yes('unchanged labels stay live without pixel writes in ten seconds: ' + (w.byName.setTextPos || 0),
    w.texts.size === s.people.length && !w.byName.createText && !w.byName.destroyText && !w.byName.setTextPos);
  // The code before this change makes 107,466 here (FORMVIEW and
  // FORMVIEWARRAY set to it). What is left is mostly the people's faces and
  // names over the head, which follow the camera every frame, and the NPCs'
  // and doors' own checks. Checking a settled item or door through a full
  // update, including reading its state twice, cost 15,220 calls a second.
  yes('the scene makes under 13,000 calls into the game a second (was 107,466 here): ' + perSecond,
    perSecond < 13000);
  yes('no open state is set on an actor or an item (SetOpen does nothing on one)',
    s.npcs.concat(s.people, s.items).every(function (i) { return !w.opens[w.localOf(i)]; }));
  yes('the player\'s world or cell is not read once for every view (getWorldSpace ' +
    Math.round((w.byName['Ref.getWorldSpace'] || 0) / 10) + ' a second)', (w.byName['Ref.getWorldSpace'] || 0) === 0);
});

// --------------------------------------------- what still reaches a view

run('each face and label follow the right person within a frame', function () {
  const w = rig();
  const s = scene(w);
  w.frames(3); // Between movement checks so a local step stays put.
  const [i, j] = s.people;
  const form = w.world.forms[i];
  form.movement.pos = [10, 20, 30];
  form.numMovementChanges++;
  w.changed(form);
  w.forms[w.localOf(j)].state.pos = [40, 50, 60];
  w.projected = [];
  w.byName = {};
  w.frame();
  yes('a server move and a local step each project the face and the name 32 units above it',
    isDeepStrictEqual(w.projected.slice(0, 4), [[10, 20, 30], [10, 20, 62], [40, 50, 60], [40, 50, 92]]));
  yes('moving people still need just one reading each',
    w.byName['NetImmerse.getNodeWorldPositionX'] === s.people.length);

  w.forms[w.localOf(i)].state.pos = [11, 21, 31];
  w.projected = [];
  w.frame();
  yes('the next frame samples the head again without a server move',
    isDeepStrictEqual(w.projected.slice(0, 2), [[11, 21, 31], [11, 21, 63]]));

  w.cameraX = 0.75;
  w.frame();
  yes('moving only the camera still moves every label in the same frame',
    w.texts.size === s.people.length && [...w.texts.values()].every(t => t.x === 750 && t.y === 500));

  form.movement.isSneaking = true;
  w.changed(form);
  w.projected = [];
  w.frame();
  yes('a hidden name leaves just its face, without changing the next label',
    w.byName.destroyText === 1 &&
    isDeepStrictEqual(w.projected.slice(0, 3), [[11, 21, 31], [40, 50, 60], [40, 50, 92]]));

  w.jumping = true;
  w.forms[w.localOf(j)].state.pos = [41, 51, 61];
  w.projected = [];
  w.frame();
  yes('when jumping skips the face check, visible names still follow their own heads',
    w.projected.length === s.people.length - 1 && isDeepStrictEqual(w.projected[0], [41, 51, 93]));
});

run('each view resolves its reference and actor once per visit', function () {
  for (const group of ['people', 'npcs', 'items', 'doors']) {
    const w = rig();
    const s = scene(w);
    const model = w.world.forms[s[group][0]];
    w.world.forms = [model];
    model.idx = 0;
    w.frames(0.1);

    w.byName = {};
    w.changed(model);
    w.frame();
    yes(group + ' find the live reference and check its type once on a packet',
      w.byName['ObjectReference.from'] === 1 && w.byName['Actor.from'] === 1);
    if (group !== 'doors') {
      yes(group + ' read the existing base once and compare it with the requested base',
        w.byName['Game.getFormEx'] === 2 && w.byName['Ref.getBaseObject'] === 1 &&
        w.byName['Form.getFormID'] === 2);
    }
    if (group === 'people') {
      const id = w.localOf(0);
      const next = w.reference(id, w.forms[PERSON_BASE]);
      next.wornHasKeyword = () => true;
      w.byName = {};
      w.frame();
      yes('the face and outfit use one fresh actor on a frame without a packet',
        w.byName['Actor.from'] === 1 && w.texts.size === 0);
      next.wornHasKeyword = () => false;
      w.frame();
      yes('the name returns as soon as the concealing outfit comes off', w.texts.size === 1);
      w.reference(id, w.forms[NPC_BASE]);
      w.changed(model);
      w.frame();
      yes('a different base at the same ID still replaces the reference',
        w.localOf(0) !== id && w.forms[w.localOf(0)].getBaseObject() === w.forms[PERSON_BASE]);
    }
  }
});

run('a name moves only on a change of screen pixel', function () {
  const w = rig();
  const count = scene(w).people.length;
  w.frames(2);
  const ids = [...w.texts.keys()];
  w.byName = {};
  w.cameraX = 0.5004;
  w.cameraY = 0.4996;
  w.frame();
  yes('subpixel camera motion keeps the same labels and pixels',
    ids.length === count && ids.every(id => w.texts.get(id).x === 500 && w.texts.get(id).y === 500) &&
    !w.byName.setTextPos);
  w.byName = {};
  w.cameraY = 0.4994;
  w.frame();
  yes('a one-pixel vertical pan moves each label once',
    w.byName.setTextPos === count && ids.every(id => w.texts.get(id).y === 501));
  w.byName = {};
  w.distance = 1000;
  w.frame();
  yes('a change of distance resizes the same labels without a move',
    !w.byName.setTextPos && ids.every(id => w.texts.get(id).size === 0.35));
  w.cameraDepth = -1;
  w.frame();
  yes('behind the camera the labels are removed', w.texts.size === 0 && w.byName.destroyText === count);
  w.byName = {};
  w.cameraDepth = 1;
  w.cameraX = 0.25;
  w.frame();
  w.frame();
  yes('recreated labels keep their new initial pixels without another move',
    w.texts.size === count && ids.every(id => !w.texts.has(id)) && !w.byName.setTextPos &&
    [...w.texts.values()].every(t => t.x === 250 && t.y === 501));
  w.byName = {};
  w.cameraX = 0.5;
  w.frame();
  yes('a pan back to the old pixel moves all the recreated labels',
    w.byName.setTextPos === count && [...w.texts.values()].every(t => t.x === 500 && t.y === 501));
});

run('hosting checks in a settled scene', function () {
  const w = rig();
  const s = scene(w);
  w.frames(2);
  const i = s.npcs[149];
  const target = w.world.forms[i].refrId;
  const local = w.localOf(i);
  w.lookups = w.inspected = 0;
  yes('a real reverse lookup finds the 150th NPC through the regular views',
    w.remoteOf(local) === target && w.lookups === 1 && w.inspected === 150);
  for (const hosted of [[], [target]]) {
    w.storage.hosted = hosted;
    w.lookups = w.inspected = 0;
    w.frames(1);
    yes('220 forms at 30 fps with ' + hosted.length + ' hosted: ' + w.lookups +
      ' reverse lookups, ' + w.inspected + ' local IDs inspected',
      w.lookups === 0 && w.inspected === 0);
    yes('the hosted state still reaches the right actor', w.animsOff[local] === !hosted.length);
  }
});

run('a diagnostic clone and a server ID wider than 32 bits', function () {
  const w = rig();
  const short = 0x12034;
  const wire = short + 0x100000000;
  const npc = { refrId: wire, baseId: NPC_BASE, movement: { worldOrCell: WORLD, pos: [0, 0, 0],
    rot: [0, 0, 0] }, numMovementChanges: 1, isHostedByOther: false };
  w.world.forms.push(npc);
  w.clones = new w.views.constructor();
  w.frame();
  w.frame();
  const local = w.localOf(0);
  const clone = w.clones.getNthFormView(0).getLocalRefrId();
  yes('an absent placed NPC gets a dynamic copy and a distinct unmapped clone',
    local >= 0xff000000 && clone !== local && w.remoteOf(local) === short && w.remoteOf(clone) === 0);
  w.lookups = w.inspected = 0;
  w.storage.hosted.push(wire);
  w.frame();
  yes('a host start on the wire ID reaches only the original on the next frame',
    w.animsOff[local] === false && w.animsOff[clone] === true);
  w.storage.hosted = [short];
  npc.numMovementChanges++;
  w.changed(npc);
  w.frame();
  yes('a move while hosting by short ID leaves the clone alone and never asks again',
    w.animsOff[local] === false && w.animsOff[clone] === true && w.asked.length === 0);
  w.storage.hosted = [];
  w.frame();
  yes('losing hosting takes effect immediately and a free NPC is requested with its wire ID',
    w.animsOff[local] === true && w.asked.length === 1 && w.asked[0] === wire);
  yes('neither the movement nor hosting changes reverse-search the views',
    w.lookups === 0 && w.inspected === 0);
});

run('a replacement NPC reuses both the slot and the local ID', function () {
  const w = rig();
  const old = 0xff000101, next = 0xff000202;
  const npc = { refrId: old, baseId: NPC_BASE, movement: { worldOrCell: WORLD, pos: [0, 0, 0],
    rot: [0, 0, 0] }, numMovementChanges: 1, isHostedByOther: true };
  w.world.forms.push(npc);
  w.storage.hosted.push(old);
  w.frame();
  w.frame();
  const local = w.localOf(0);
  yes('the first NPC is hosted here', w.animsOff[local] === false && w.remoteOf(local) === old);
  w.world.forms[0] = { ...npc, refrId: next };
  w.frame();
  // Skyrim can reuse an ID after the old reference is deleted next frame.
  w.nextLocal = local;
  w.frame();
  yes('the replacement maps to its own server ID without inheriting hosting',
    w.deleted.includes(local) && w.localOf(0) === local && w.remoteOf(local) === next && w.animsOff[local] === true);
  w.storage.hosted.push(next);
  w.frame();
  yes('the replacement starts hosting on its own ID', w.animsOff[local] === false);
  w.storage.hosted = [old];
  w.frame();
  yes('the old ID alone cannot keep it hosted', w.animsOff[local] === true);
});

// #9534. The reliable death arrives before the next move. The last
// move still says alive, including when the two-second timer reapplies it.
run('a server NPC stays down after its death', function () {
  const w = rig();
  const s = scene(w);
  w.frames(2);
  const i = s.npcs[7];
  const form = w.world.forms[i];
  const id = w.localOf(i);
  const moves = w.moves[id];
  const anims = w.anims[id];
  const tick = s.npcs[8];
  const timed = w.world.forms[tick];
  const timedId = w.localOf(tick);
  const prior = w.moves[timedId];
  timed.serverNpcHealth = true;
  timed.isDead = true;
  w.changed(timed);
  form.serverNpcHealth = true;
  form.movement.isDead = false;
  form.isDead = true;
  form.animation = { animEventName: 'AttackStart', numChanges: 2 };
  form.numMovementChanges++;
  w.changed(form);
  w.frames(5);
  yes('a stale running packet and two movement ticks leave a corpse in place',
    w.moves[id] === moves);
  yes('even with no new packet the clock never asks a corpse to move',
    w.moves[timedId] === prior);
  yes('a late attack does not put a corpse back in a combat pose',
    w.anims[id] === anims);

  form.isDead = false;
  form.numMovementChanges++;
  w.changed(form);
  w.frame();
  yes('a living form moves again after the server brings it back',
    w.moves[id] === moves + 1);
});

run('a change reaches its view on the next frame', function () {
  const w = rig();
  const s = scene(w);
  w.frames(2);
  const i = s.npcs[7];
  const form = w.world.forms[i];
  const local = w.localOf(i);
  const movesBefore = w.moves[local] || 0;
  form.movement = { worldOrCell: WORLD, pos: [50, 0, 0], rot: [0, 0, 0], isWeapDrawn: false };
  form.numMovementChanges++;
  w.changed(form);
  w.frame();
  yes('a move the server sent is put on the NPC on the next frame', (w.moves[local] || 0) === movesBefore + 1);

  const outfitsBefore = w.outfits[local] || 0;
  form.equipment = { numChanges: 2, inv: { entries: [] } };
  w.changed(form);
  w.frame();
  yes('a new outfit is put on on the next frame', (w.outfits[local] || 0) === outfitsBefore + 1);

  const d = s.doors[3];
  const door = w.world.forms[d];
  w.frames(1);
  const opensBefore = w.opens[door.refrId] || 0;
  door.isOpen = true;
  w.changed(door);
  w.frame();
  yes('a door the server opened is opened on the next frame',
    (w.opens[door.refrId] || 0) > opensBefore && w.forms[door.refrId].state.open === 1);
});

run('server changes on consecutive frames', function () {
  const w = rig();
  const s = scene(w);
  w.frames(2);
  const door = w.world.forms[s.doors[0]];
  const item = w.world.forms[s.items[0]];
  const d = w.forms[door.refrId].state;
  const r = w.forms[w.localOf(s.items[0])].state;
  for (const flag of [true, false]) {
    door.isOpen = flag;
    item.isHarvested = flag;
    w.changed(door);
    w.changed(item);
    w.frame();
    yes('open ' + flag + ' on the first frame', d.open === (flag ? 1 : 3));
    yes('harvested ' + flag + ' on the first frame', r.disabled === flag);
  }
  yes('server changes leave no correction notes', !w.storage.viewStateCorrectionCount);
  yes('a rapid change cannot leave a latent disable or deletion behind',
    !w.byName['Ref.disable'] && !w.byName['Ref.enable'] && !w.deleted.length);
});

run('an item accepts changes while waiting for its spawn', function () {
  const w = rig();
  w.pendingSpawns = [];
  const item = { refrId: 0xff000100, baseId: ITEM_BASE, numMovementChanges: 0,
    movement: { worldOrCell: WORLD, pos: [1, 2, 3], rot: [0, 0, 0] } };
  w.world.forms.push(item);
  w.frames(0.2);
  const id = w.localOf(0);
  item.isHarvested = true;
  w.changed(item);
  w.frame();
  yes('no state is applied to the pending spawn', w.pendingSpawns.length === 1 &&
    !w.forms[id].state.disabled && !w.moves[id]);
  w.pendingSpawns.shift()();
  w.frame();
  yes('the first ready frame uses the new flag and the initial position',
    w.forms[id].state.disabled && w.moves[id] === 1 && !w.storage.viewStateCorrectionCount);
});

run('an item is replaced while its first spawn is pending', function () {
  const w = rig();
  w.pendingSpawns = [];
  const item = { refrId: 0xff000100, baseId: ITEM_BASE, numMovementChanges: 0, isDisabled: true,
    movement: { worldOrCell: WORLD, pos: [3, 4, 5], rot: [0, 0, 0] } };
  w.world.forms.push(item);
  w.frame(); // Allocate the view.
  w.frame(); // Start the spawn.
  const gone = w.localOf(0);
  yes('the first local item is waiting for completion', gone >= 0xff000000 && w.pendingSpawns.length === 1);
  delete w.forms[gone];
  w.frame();
  const id = w.localOf(0);
  yes('both spawns are waiting for their last native call', gone !== id && w.pendingSpawns.length === 2);
  w.pendingSpawns.shift()();
  w.frame();
  yes('the old completion cannot move or hide its replacement', !w.forms[id].state.disabled && !w.moves[id]);
  w.pendingSpawns.shift()();
  w.frame();
  yes('the new completion applies both changes once', w.forms[id].state.disabled && w.moves[id] === 1 &&
    w.forms[id].state.pos[0] === 3);
});

run('a placed door arrives after its server state', function () {
  const w = rig();
  const id = 0x20001;
  const door = { refrId: id, baseId: DOOR_BASE, isDisabled: true, isOpen: true, isLocked: false, lockLevel: 25 };
  w.world.forms.push(door);
  w.frames(0.2);
  const pending = w.reference(id, null);
  w.frame();
  yes('an unresolved door base is left alone', !pending.state.disabled && !w.opens[id]);
  const r = w.reference(id, w.forms[DOOR_BASE]);
  w.frame();
  yes('a newly loaded door takes the pending disabled and open flags', r.state.disabled && r.state.open === 1);
  w.frames(1);
  yes('the harvest check leaves the server-disabled door alone', r.state.disabled && !w.storage.viewStateCorrectionCount);
  door.isHarvested = true;
  door.isDisabled = false;
  w.changed(door);
  w.frame();
  yes('harvested alone still hides it', r.state.disabled);
  door.isHarvested = false;
  w.changed(door);
  w.frame();
  yes('the last flag clearing enables the door immediately', !r.state.disabled);
  delete door.isDisabled;
  door.disabled = true;
  w.changed(door);
  w.frame();
  yes('older servers can still disable the door', r.state.disabled);
  delete door.disabled;
  delete door.isOpen;
  w.changed(door);
  w.frame();
  yes('absent flags mean enabled and shut, with no local correction', !r.state.disabled && r.state.open === 3 &&
    !w.storage.viewStateCorrectionCount);
  delete w.forms[id];
  w.crosshair = id;
  w.frame();
  w.crosshair = 0;
  const loaded = w.reference(id, w.forms[DOOR_BASE]);
  loaded.state.open = 1;
  loaded.state.disabled = true;
  loaded.state.locked = true;
  loaded.state.level = 80;
  w.frame();
  yes('a reloaded door takes the unchanged server lock and level on the first ready frame',
    loaded.state.locked === false && loaded.state.level === 25);
  yes('another load of the same ID takes both flags immediately without reporting drift',
    loaded.state.open === 3 && !loaded.state.disabled && !w.storage.viewStateCorrectionCount);
});

run('only a local change needs a correction', function () {
  const w = rig();
  const s = scene(w);
  w.frames(2);
  const i = s.items[0];
  const itemId = w.localOf(i);
  const d = w.world.forms[s.doors[0]];
  const door = w.forms[d.refrId];
  w.world.forms[i].movement.pos = [44, 52, 60];
  w.world.forms[i].numMovementChanges++;
  w.world.forms[i].isHostedByOther = true;
  w.changed(w.world.forms[i]);
  w.frame();
  yes('the server can take over an item and move it on the next frame',
    w.forms[itemId].state.pos[0] === 44);
  w.world.forms[i].isHostedByOther = false;
  w.changed(w.world.forms[i]);
  w.frame();
  const sets = w.opens[d.refrId];
  door.state.open = 4;
  w.forms[itemId].state.disabled = true;
  w.frames(0.8);
  yes('an animation already closing is not restarted', w.opens[d.refrId] === sets);
  const notes = (w.storage.viewStateCorrections || []).map(line => JSON.parse(line));
  yes('a locally disabled item is recorded and shown again', !w.forms[itemId].state.disabled &&
    notes.length === 1 && notes[0].what === 'enabled' && notes[0].id === itemId.toString(16));
  delete w.forms[itemId];
  w.frames(0.8);
  yes('a missing item is spawned again at the server position',
    w.localOf(i) !== itemId && w.forms[w.localOf(i)].state.pos[0] === 44);
});

run('what moves with this game and not the server', function () {
  const w = rig();
  const s = scene(w);
  w.frames(2);
  const i = s.npcs[11];
  const local = w.localOf(i);
  const refrId = w.world.forms[i].refrId;
  w.crosshair = local;
  w.visits = {};
  w.frames(1);
  yes('the NPC under the crosshair is updated every frame: ' + (w.visits[refrId] || 0), (w.visits[refrId] || 0) >= 29);
  w.crosshair = 0;

  const j = s.npcs[12];
  const localJ = w.localOf(j);
  w.frames(1);
  w.storage.hosted = [w.world.forms[j].refrId];
  w.frame();
  yes('when this game starts hosting an NPC its view hands it its own animations on the next frame',
    w.animsOff[localJ] === false);
  w.storage.hosted = [];
  w.frame();
  yes('and takes them back on the next frame when it stops', w.animsOff[localJ] === true);

  const k = s.npcs[13];
  w.world.forms[k].burn = { on: true };
  w.changed(w.world.forms[k]);
  w.frame();
  w.neighbour = 0;
  w.frames(1);
  yes('a form a gamemode neighbour script reads runs it every frame: ' + w.neighbour, w.neighbour >= 29);
});

run('the clocks a view keeps', function () {
  const w = rig();
  const s = scene(w);
  w.frames(2);
  // The game switched an NPC off by itself; the server has it on.
  const i = s.npcs[20];
  const refr = w.forms[w.localOf(i)];
  refr.state.disabled = true;
  w.frames(0.8);
  yes('an NPC the game switched off is switched on again within 666 ms, as before', refr.state.disabled === false);

  // The game opened a door by itself; the server has it shut.
  const door = w.world.forms[s.doors[5]];
  w.forms[door.refrId].state.open = 1;
  w.frames(0.2);
  yes('a door the game opened by itself is shut again within 133 ms, as before', w.forms[door.refrId].state.open === 3);

  // The game deleted an NPC's reference (cell cleanup).
  const j = s.npcs[21];
  const before = w.localOf(j);
  delete w.forms[before];
  w.frames(0.8);
  const after = w.localOf(j);
  yes('an NPC whose reference the game deleted is spawned again within 666 ms', after !== 0 && after !== before && !!w.forms[after]);
});

// ------------------------------------- what the clocks note (#8486)

run('numeric correction records in Skyrim Platform storage', function () {
  const sp = {};
  require('node:vm').runInNewContext(fs.readFileSync(path.join(ROOT, '..',
    'skyrim-platform/src/platform_se/skyrim_platform/assets/storageProxy.js'), 'utf8'))(sp);
  const w = rig({ storage: sp.storage });
  const door = w.reference(0x20001, w.forms[DOOR_BASE]);
  w.world.forms.push({ refrId: door.getFormID(), baseId: DOOR_BASE, isOpen: false });
  w.frames(0.2);
  const count = () => sp.storage.viewStateCorrectionCount;
  yes('an unset count really is a function in the game', typeof count() === 'function');
  door.state.open = 1;
  w.frames(0.2);
  const notes = () => sp.storage.viewStateCorrections.map(line => JSON.parse(line));
  yes('the first correction and count are numeric from a fresh game',
    count() === 1 && notes()[0].n === 1 && notes()[0].what === 'open');
  door.state.open = 1;
  w.frames(0.2);
  yes('a repeated correction increments the count without another note', count() === 2 && notes().length === 1);
  sp.storage.viewStateCorrectionCount = 0xffffffff;
  door.state.disabled = true;
  w.frames(0.8);
  yes('an existing numeric count still increases beyond 32 bits',
    count() === 0x100000000 && notes()[1].n === count() && notes()[1].what === 'enabled');
  sp.storage.viewStateCorrectionCount = 'invalid11';
  door.state.disabled = true;
  w.frames(0.8);
  yes('a count left as text across a reload recovers on a repeat', count() === 1 && notes().length === 2);
});

run('a door correction can identify the matching local event', function () {
  const w = rig();
  const view = w.watchDoors();
  const other = w.reference(0xffeeee11, w.forms[NPC_BASE]);
  other.getDisplayName = () => 'private';
  const doors = Array.from({ length: 17 }, (_, i) => {
    const id = 0x20001 + i;
    w.world.forms.push({ refrId: id, baseId: DOOR_BASE, isOpen: i === 1, numChanges: 1 });
    return w.reference(id, w.forms[DOOR_BASE]);
  });
  w.frames(0.3);
  const open = (i, cause) => w.fire('open', { target: doors[i], cause });
  const close = (i, cause) => w.fire('close', { target: doors[i], cause });
  const note = i => (w.storage.viewStateCorrections || []).map(s => JSON.parse(s))
    .find(n => n.id === doors[i].getFormID().toString(16));
  const matched = i => note(i)?.doorEvent;
  doors.slice(0, 15).forEach((r, i) => { r.state.open = i === 1 ? 4 : 2; });
  open(0, w.player);
  close(1, other);
  open(2);
  open(3, doors[1]);
  open(4, w.player); close(4, other);
  open(5, other); open(5, w.player);
  open(6, other); w.changed(w.world.forms[6]);
  open(7, other); w.world.forms[7] = { ...w.world.forms[7] };
  open(8, other); w.fire('objectLoaded', { object: doors[8], isLoaded: false });
  open(9, other); doors[9].state.open = 3;
  open(10, other); w.fire('objectLoaded', { object: doors[10], isLoaded: true });
  open(11, other); w.views.destroyForm(11);
  open(12, other); w.world.forms[12].isOpen = true; w.changed(w.world.forms[12]);
  open(13, other); open(13, { getFormID() { throw Error('gone'); } });
  w.fire('open', { target: other, cause: w.player });
  yes('receiving an event alone never moves a door or emits a correction',
    doors[0].state.open === 2 && !w.storage.viewStateCorrectionCount);
  w.frames(0.2);
  yes('a local opening records the event and age as well as the observed and intended states',
    matched(0)?.action === 'open' && matched(0).cause === 'self' && matched(0).ageMs >= 0 &&
    matched(0).ageMs < 250 && note(0).had === 2 && note(0).server === false);
  yes('a closing door identifies another actor without identifying the person',
    matched(1)?.action === 'close' && matched(1).cause === 'actor' && note(1).had === 4 &&
    note(1).server === true && !/private|ffeeee11|near/i.test(JSON.stringify(note(1))));
  yes('a missing cause and an object are different from no event',
    matched(2)?.cause === 'none' && matched(3)?.cause === 'reference' && note(14) && !matched(14));
  yes('only the last valid event can describe a correction',
    !matched(4) && matched(5)?.cause === 'self' && !matched(13));
  yes('matching ids cannot carry an event past a packet, model replacement or reload',
    [6, 7, 8, 10].every(i => note(i) && !matched(i)));
  yes('a new view and a server change are initial writes, never corrections', !note(11) && !note(12));
  for (const i of [9, 11]) doors[i].state.open = 1;
  doors[12].state.open = 3;
  w.frames(0.2);
  yes('a successful check, new view or server change consumes any older event',
    [9, 11, 12].every(i => note(i) && !matched(i)));
  w.storage.view = {};
  doors[15].state.open = 1;
  open(15, other);
  w.storage.view = view;
  w.frames(0.2);
  yes('an old listener cannot write through a replacement owner', note(15) && !matched(15));
  doors[16].state.open = 1;
  open(16, other);
  w.now += 1000;
  w.frame();
  yes('a late frame cannot attribute an old action to the correction', note(16) && !matched(16));
});

run('only recent doors in the current visit can have event evidence', function () {
  const w = rig();
  w.watchDoors();
  const doors = Array.from({ length: 23 }, (_, i) => {
    const id = 0x30001 + i;
    w.world.forms.push({ refrId: id, baseId: DOOR_BASE });
    return w.reference(id, w.forms[DOOR_BASE]);
  });
  w.frames(0.3);
  doors.forEach(target => w.fire('open', { target, cause: w.player }));
  doors[0].state.open = doors[22].state.open = 1;
  w.frames(0.2);
  const notes = () => (w.storage.viewStateCorrections || []).map(line => JSON.parse(line));
  yes('the last 20 different door events fit, and the oldest is evicted',
    notes().length === 2 && !notes()[0].doorEvent && notes()[1].doorEvent?.cause === 'self');
  w.fire('open', { target: doors[3], cause: w.player });
  w.fire('preLoadGame');
  doors[3].state.open = 1;
  w.frames(0.2);
  yes('a new visit discards an event even before the views change',
    notes().length === 3 && !notes()[2].doorEvent);
});

run('a cause can arrive after the first unclassified correction', function () {
  const w = rig();
  const view = w.watchDoors();
  const doors = Array.from({ length: 7 }, (_, i) => {
    const id = 0x40001 + i;
    w.world.forms.push({ refrId: id, baseId: DOOR_BASE });
    return w.reference(id, w.forms[DOOR_BASE]);
  });
  const notes = () => (w.storage.viewStateCorrections || []).map(line => JSON.parse(line));
  const open = i => {
    doors[i].state.open = 1;
    w.fire('open', { target: doors[i], cause: w.player });
  };
  w.frames(0.3);
  doors[0].state.open = 1;
  w.frames(0.2);
  open(0);
  w.frames(0.2);
  open(0);
  w.frames(0.2);
  yes('the first event is recorded once even after a correction had no event',
    notes().length === 2 && !notes()[0].doorEvent && notes()[1].doorEvent?.cause === 'self' &&
    w.storage.viewStateCorrectionCount === 3);
  open(1);
  w.frames(0.2);
  doors[1].state.open = 1;
  w.frames(0.2);
  yes('an unclassified repeat cannot displace a known cause',
    notes().filter(n => n.id === '40002').length === 1 && w.storage.viewStateCorrectionCount === 5);
  function stale(i, description, interrupt) {
    open(i);
    interrupt();
    w.frames(0.2);
    const last = notes().find(n => n.id === doors[i].getFormID().toString(16));
    yes(description, last && !last.doorEvent && doors[i].state.open === 3);
  }
  stale(2, 'suspended updates discard the previous event before another frame', () => {
    view.setFormViewUpdateAllowed(false);
    view.setFormViewUpdateAllowed(true);
  });
  stale(3, 'returning to the main menu discards the previous event before another frame', () => {
    w.fire('menuOpen', { name: 'Main' });
    w.fire('menuClose', { name: 'Main' });
  });
  stale(4, 'a disappearing target cannot leave an earlier event attached', () => {
    w.fire('close', { target: null });
  });
  stale(5, 'a disappearing object on unload discards earlier events', () => {
    w.fire('objectLoaded', { object: null, isLoaded: false });
  });
  doors[6].getParentCell = () => { throw Error('private'); };
  open(6);
  w.frames(0.2);
  const failed = notes().find(n => n.id === '40007');
  yes('native read failures keep the event without copying exception details',
    failed?.readFailed === true && failed.doorEvent?.cause === 'self' && !JSON.stringify(failed).includes('private'));
});

run('only a translation the two-second check requested is a position correction', function () {
  const w = rig({ realMovement: true });
  const id = 0x1a67c;
  const ref = w.reference(id, w.forms[NPC_BASE]);
  const seat = { getFormID: () => 0x250bbf6a, getBaseObject: () => ({ getFormID: () => 0x103442 }) };
  let seated = false, writes = 0, yaw = 0;
  Object.assign(ref, {
    getLinkedRef: () => seat, getCurrentPackage: () => ({ getFormID: () => 0x72a09 }),
    getFurnitureReference: () => seated ? seat : null, getSitState: () => seated ? 3 : 0,
    isDead: () => false, getAngleZ: () => yaw, getActorValue: () => 0, getActorValuePercentage: () => 1,
    isSprinting: () => false, isSneaking: () => false, isWeaponDrawn: () => false,
    keepOffsetFromActor() {}, setHeadTracking() {}, blockActivation() {},
    translateTo(x, y, z, rx, ry, rz) { writes++; ref.state.pos = [x, y, z]; yaw = rz; },
  });
  const model = {
    refrId: id + 0x100000000, baseId: NPC_BASE, serverNpcHealth: true, isHostedByOther: true,
    numMovementChanges: 1, movement: {
      worldOrCell: WORLD, pos: [400, 0, 0], rot: [0, 0, 0], runMode: 'Standing', speed: 0,
      isSneaking: false, isBlocking: false, isWeapDrawn: false, isDead: false, direction: 0, healthPercentage: 1,
    },
  };
  w.world.forms.push(model);
  w.frames(0.2);
  yes('initial placement moves the actor without a correction', writes === 1 && !w.storage.viewStateCorrectionCount);
  function tick() { w.now += 2100; w.frame(); }
  function unchanged(label, pos) {
    ref.state.pos = pos;
    const before = w.storage.viewStateCorrectionCount || 0;
    tick();
    yes(label, writes === 1 && ref.state.pos === pos && (w.storage.viewStateCorrectionCount || 0) === before);
  }
  unchanged('standing eight units away needs no translation or note', [408, 0, 0]);
  unchanged('standing at a different height needs no translation or note', [400, 0, 60]);
  w.mount = model.thornswoodMount = 0xff000222;
  unchanged('the saddle moves an attached rider without a correction', [520, 0, 60]);
  w.mount = model.thornswoodMount = 0;
  model.thornswoodRider = 0xff000111;
  unchanged('the rider moves the local horse without a correction', [520, 0, 0]);
  model.thornswoodRider = 0;
  seated = true;
  unchanged('a carriage seat owns the driver position without a correction', [520, 0, 0]);
  seated = false;
  ref.state.pos = model.movement.pos.slice();
  const beforeTurn = w.storage.viewStateCorrectionCount;
  yaw = 90;
  tick();
  yes('a large turn still rotates without a position correction', writes === 2 && yaw === 0 &&
    w.storage.viewStateCorrectionCount === beforeTurn);

  // A running character keeps the client's 0.2 s lead. The repeated
  // translation has zero distance even though the server position is behind.
  model.serverNpcHealth = false;
  Object.assign(model.movement, { runMode: 'Running', speed: 200 });
  model.numMovementChanges++;
  w.changed(model);
  w.frame();
  tick();
  yes('repeating the same predicted target keeps the lead without a correction', writes === 4 &&
    ref.state.pos[1] === 40 && w.storage.viewStateCorrectionCount === beforeTurn);
  Object.assign(model.movement, { runMode: 'Standing', speed: 0 });
  model.numMovementChanges++;
  w.changed(model);
  w.frame();
  ref.state.pos = [520, 0, 0];
  tick();
  const note = JSON.parse((w.storage.viewStateCorrections || [])[0] || '{}');
  yes('on foot the real translation records the position before the write',
    writes === 6 && ref.state.pos[0] === 400 && w.storage.viewStateCorrectionCount === 1 &&
    note.what === 'moved' && note.had[0] === 520 && note.server[0] === 400 && note.dist === 120);
  const beforeRetire = w.storage.viewStateCorrectionCount;
  ref.state.pos = [900, 0, 0];
  ref.getWorldSpace = () => ({ getFormID: () => WORLD + 1 });
  tick();
  yes('a different cell still retires the reference without reporting a translation',
    w.localOf(0) === 0 && writes === 6 && w.storage.viewStateCorrectionCount === beforeRetire);
});

run('a hosted item moves and then changes cells', function () {
  const w = rig({ realMovement: true });
  const item = { refrId: 0xff000100, baseId: ITEM_BASE, numMovementChanges: 0, isHostedByOther: true,
    movement: { worldOrCell: WORLD, pos: [90, 0, 0], rot: [0, 0, 0], runMode: 'Standing', direction: 0 } };
  w.pendingSpawns = [];
  w.world.forms.push(item);
  w.frames(0.2);
  const ref = w.forms[w.localOf(0)];
  let writes = 0;
  ref.getAngleZ = () => 0;
  ref.translateTo = (x, y, z) => { writes++; ref.state.pos = [x, y, z]; };
  w.pendingSpawns.shift()();
  w.frame();
  ref.state.pos[0] = 30;
  w.frames(2.2);
  const note = JSON.parse((w.storage.viewStateCorrections || [])[0] || '{}');
  yes('an item without an actor records the true 60-unit correction',
    writes === 2 && ref.state.pos[0] === 90 && note.what === 'moved' && note.dist === 60);
  item.movement.worldOrCell++;
  item.numMovementChanges++;
  w.changed(item);
  w.frame();
  yes('the server changing cells retires the item without another move or note',
    !w.localOf(0) && writes === 2 && w.storage.viewStateCorrectionCount === 1);
});

run('what the clocks note', function () {
  const w = rig();
  const s = scene(w);
  w.frames(2);
  const notes = function () {
    return (w.storage.viewStateCorrections || []).map(function (x) { return JSON.parse(x); });
  };
  yes('a settled scene leaves no note: setting the server\'s state the first time is not a correction',
    notes().length === 0 && !w.storage.viewStateCorrectionCount);

  const door = w.world.forms[s.doors[2]];
  door.isOpen = true;
  w.changed(door);
  w.frames(1);
  yes('a door the server opened leaves no note', notes().length === 0);

  const i = s.npcs[30];
  const local = w.localOf(i);
  w.forms[local].state.disabled = true;
  w.frames(0.8);
  let n = notes();
  yes('an NPC the game switched off leaves one "enabled" note with the reference, the server\'s id and both states',
    n.length === 1 && n[0].what === 'enabled' && n[0].id === local.toString(16) &&
    n[0].remote === w.world.forms[i].refrId.toString(16) && n[0].had === 'disabled' && n[0].server === 'enabled' &&
    n[0].kind === 'actor' && n[0].base === NPC_BASE.toString(16) && n[0].n === 1);

  const d = w.world.forms[s.doors[6]];
  w.forms[d.refrId].state.open = 1;
  w.frames(0.2);
  n = notes();
  yes('a door the game opened by itself leaves one "open" note (game 1, server shut)',
    n.length === 2 && n[1].what === 'open' && n[1].id === d.refrId.toString(16) && n[1].had === 1 && n[1].server === false);

  w.forms[d.refrId].state.open = 1;
  w.frames(0.2);
  w.forms[d.refrId].state.open = 1;
  w.frames(0.2);
  yes('the same door opened again is counted, not noted again (count ' + w.storage.viewStateCorrectionCount + ')',
    notes().length === 2 && w.storage.viewStateCorrectionCount === 4);

  const j = s.npcs[31];
  const form = w.world.forms[j];
  form.movement = { worldOrCell: WORLD, pos: [400, 0, 0], rot: [0, 0, 0], isWeapDrawn: false };
  form.numMovementChanges++;
  w.changed(form);
  w.frames(2.2);
  yes('a move the server sent leaves no note', notes().length === 2);

  w.forms[w.localOf(j)].state.pos = [400, 120, 0];
  w.frames(2.2);
  n = notes();
  yes('an NPC the game moved 120 units off the server\'s place leaves one "moved" note at the 2 s clock',
    n.length === 3 && n[2].what === 'moved' && n[2].dist === 120 && n[2].had[1] === 120 && n[2].server[0] === 400);

  w.forms[w.localOf(s.npcs[32])].state.pos = [3, 0, 0];
  w.frames(2.2);
  yes('a drift under 8 units is not a move', notes().length === 3);
});

{
  const src = fs.readFileSync(FORMVIEW, 'utf8');
  yes('formView.ts keeps the last ' + 'VIEW_CORRECTIONS_KEPT notes and never lets one throw into the update',
    /export const VIEW_CORRECTIONS_KEPT = 20;/.test(src) && /while \(list\.length > VIEW_CORRECTIONS_KEPT\)/.test(src));
}

// ------------------------------------------------- every write is counted

{
  const src = fs.readFileSync(REMOTESERVER, 'utf8').split('\r').join('');
  const methods = src.split(/\n  (?=private |public |protected )/);
  const writers = methods.filter(function (m) {
    return !/^private changed\(/.test(m) && /\bform\.\w+\s*=[^=]|\(form as Record<string, unknown>\)\[[^\]]+\]\s*=/.test(m);
  });
  const missing = writers.filter(function (m) { return m.indexOf('this.changed(form)') < 0; })
    .map(function (m) { return (m.match(/^\w+\s+(\w+)/) || [])[1] || m.slice(0, 40); });
  yes('remoteServer.ts: every handler that writes to a form counts the change (' + writers.length +
    ' handlers' + (missing.length ? '; missing in ' + missing.join(', ') : '') + ')',
    writers.length >= 6 && missing.length === 0);
  yes('remoteServer.ts: changed() adds one to numChanges',
    /private changed\(form: FormModel\): void \{\s*form\.numChanges = \(form\.numChanges \|\| 0\) \+ 1;/.test(src));
}

console.log('');
console.log(pass + ' passed, ' + fail + ' failed');
process.exit(fail ? 1 : 0);
