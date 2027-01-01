// test-lock-sync.js
//
//     node skymp5-client/test-lock-sync.js
//
// Thornswood #9062. Every game kept its own copy of each lock: two people at
// one locked chest each found it locked, a lock one of them picked stayed
// shut for the other, and nothing was kept over a restart.
//
// The fix: the server keeps each lock (MpObjectReference::HasLock,
// unit/LockTest.cpp) and sends it as the isLocked property. This game shows
// it with the game's own Lock (ModelApplyUtils.applyModelIsLocked). A placed
// reference the server holds as the plugins place it is not sent, and its
// lock there is the one this game loaded it with (ServerLocks.notePlaced).
// When a lock the server keeps shut opens here (the lockpicking game was
// won, or a key opened it), the server is told (OpenLock), and a press on it
// carries the opening (openedLock), since the two may arrive in either order.
// A lockpick that breaks in the lockpicking game is told to the server too
// (BreakLockpick, Thornswood #9463), with the reference whose lock it was:
// the server owns the pack, and its next inventory handed the pick back.
// A latched half of a load door (lockLatch) is the one locked reference
// whose press is sent: it goes through and the lock stays shut.
//
// WHAT THIS RUNS. The real serverLocks.ts, modelApplyUtils.ts,
// objectReferenceEx.ts and activationService.ts with their types stripped,
// over stand-ins for skyrimPlatform and the client's other modules.
'use strict';

const fs = require('fs');
const path = require('path');

const SRC = path.join(__dirname, 'src');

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
  js = js.replace(/^import\s+\*\s+as\s+(\w+)\s+from\s+["']([^"']+)["'];?/gm, function (m, name, from) {
    return 'const ' + name + ' = __stub(' + JSON.stringify(from) + ');';
  });
  const exported = [];
  js = js.replace(/^export\s+(class|const|let|function)\s+(\w+)/gm, function (m, kind, name) {
    exported.push(name);
    return kind + ' ' + name;
  });
  js += '\nreturn { ' + exported.join(', ') + ' };';
  return new Function('__stub', js)(function (from) {
    if (!(from in stubs)) {
      throw new Error('no stand-in for ' + from);
    }
    return stubs[from];
  });
}

const FormType = { Activator: 24, Container: 28, Door: 29, Furniture: 40, Flora: 39, Tree: 38, Ammo: 42, Armor: 26,
  Book: 27, Ingredient: 30, Light: 31, Potion: 46, ScrollItem: 23, SoulGem: 52, Weapon: 41, Misc: 32, Key: 45, NPC: 43 };
const OPEN_LOCK = 36;
const BREAK_LOCKPICK = 38;
const ACTIVATE = 2;

const storage = {};
const skills = load(path.join(SRC, 'features', 'paidUnlocks.ts'), { skyrimPlatform: { storage } });
const visible = new Map();
const { ServerLocks } = load(path.join(SRC, 'view', 'serverLocks.ts'), {
  'skyrimPlatform': { ObjectReference: {} },
});

// The real dealWithPlacedRefs, with dealWithRef counted in place of the
// real one (which sets the game's activation block, not looked at here).
const { ObjectReferenceEx: RealObjectReferenceEx } = load(path.join(SRC, 'extensions', 'objectReferenceEx.ts'), {
  'skyrimPlatform': { FormType: FormType, Flora: { from: function () { return null; } },
    TreeObject: { from: function () { return null; } }, MotionType: {}, Form: {},
    Game: { getFormEx: id => visible.get(id) }, ObjectReference: { from: ref => ref }, Cell: {} },
  '../features/paidUnlocks': skills,
  '../sync/movement': {},
  './formTypeEx': { FormTypeEx: { isItem: function () { return false; } } },
  '../view/serverLocks': { ServerLocks: ServerLocks },
});
const dealt = [];
const realDealWithRef = RealObjectReferenceEx.dealWithRef;
RealObjectReferenceEx.dealWithRef = function (refr) { dealt.push(refr.getFormID()); };
const ObjectReferenceEx = RealObjectReferenceEx;

const { ModelApplyUtils } = load(path.join(SRC, 'view', 'modelApplyUtils.ts'), {
  'skyrimPlatform': { FormType: FormType, ObjectReference: {}, Game: {}, TextureSet: {}, NetImmerse: {} },
  '../sync/inventory': { applyInventory: function () { } },
  '../extensions/objectReferenceEx': { ObjectReferenceEx: ObjectReferenceEx },
  './serverLocks': { ServerLocks: ServerLocks },
  '../logging': { logError: function () { }, logTrace: function () { } },
  'src/services/messages/createActorMessage': {},
});

// Local ids at or past 0xff000000 are this game's own copies of the server's
// references; the rest are the load order's, the same here and there.
const remoteOf = { 0xff000a01: 0xff000123, 0xff000a02: 0xff000456 };
function localIdToRemoteId(id) { return id < 0xff000000 ? id : (remoteOf[id] || 0); }

// The real count of what the server's pack moved in this person's own pack
// (inventory.ts, Thornswood #9544), lifted out of the file whole: packMoved
// is what takeAway and the add loop call, by base id, on the player.
const PACK = (function () {
  const src = fs.readFileSync(path.join(SRC, 'sync', 'inventory.ts'), 'utf8').split('\r').join('');
  const a = src.indexOf('const packTook = new Map');
  const b = src.indexOf('\n', src.indexOf('export const packNetOnPlayer'));
  if (a < 0 || b < 0) { return null; }
  const js = stripTypes(src.slice(a, b)).replace(/^export\s+/gm, '');
  return new Function(js + '\nreturn { packMoved: packMoved, ownRemovals: ownRemovals, packNetOnPlayer: packNetOnPlayer };')();
})();
yes('the count of the server pack\'s moves is in inventory.ts', !!PACK);
const takeAwayCounts = /removeInventoryItems\(refr\.getFormID\(\)[\s\S]{0,400}?if \(refr\.getFormID\(\) === 0x14\) \{\s*packMoved\(baseId, -counts\.reduce/.test(
  fs.readFileSync(path.join(SRC, 'sync', 'inventory.ts'), 'utf8'));
const addCounts = /TESModPlatform\.addItemEx\(\.\.\.addItemExArgs\);\s*\}\s*if \(refr\.getFormID\(\) === 0x14\) \{\s*packMoved\(e\.baseId, e\.count\);/.test(
  fs.readFileSync(path.join(SRC, 'sync', 'inventory.ts'), 'utf8'));
yes('and takeAway and the add loop count what they move on the player', takeAwayCounts && addCounts);

const { ActivationService } = load(path.join(SRC, 'services', 'services', 'activationService.ts'), {
  'skyrimPlatform': { FormType: FormType, Actor: {}, Form: {} },
  './clientListener': { ClientListener: function () { } },
  '../../messages': { MsgType: { Activate: ACTIVATE, OpenLock: OPEN_LOCK, BreakLockpick: BREAK_LOCKPICK } },
  '../../sync/inventory': { getInventory: function () { return { entries: [] }; },
    ownRemovals: PACK.ownRemovals, packNetOnPlayer: PACK.packNetOnPlayer },
  '../../view/worldViewMisc': { localIdToRemoteId: localIdToRemoteId },
  './lastInvService': { LastInvService: function () { } },
  './remoteServer': { RemoteServer: function () { } },
  '../../logging': { logError: function () { }, logTrace: function () { } },
  '../events/connectionMessage': {},
  '../messages/customPacketMessage': {},
  '../../extensions/objectReferenceEx': { ObjectReferenceEx: ObjectReferenceEx },
  '../../features/paidUnlocks': skills,
  '../../view/serverLocks': { ServerLocks: ServerLocks },
});

function ref(id, type, locked) {
  const r = { id: id, type: type, locked: locked, lockCalls: [] };
  r.getFormID = function () { return r.id; };
  r.getBaseObject = function () { return { getType: function () { return r.type; }, getFormID: () => 1 }; };
  r.getLockLevel = () => 25;
  r.blockActivation = v => { r.blocked = v; };
  r.is3DLoaded = () => true;
  r.isLocked = function () { return r.locked; };
  r.lock = function (v, asOwner) { r.lockCalls.push([v, asOwner]); r.locked = v; };
  r.getOpenState = function () { return 3; };
  r.isDisabled = function () { return false; };
  return r;
}

function rig() {
  const w = { handlers: {}, sent: [], menus: {}, picks: 5, notices: [], mount: 0, dismounts: 0 };
  const pickForm = { getFormID: function () { return 0xa; } };
  const me = { getFormID: function () { return 0x14; },
    getItemCount: function (f) { return f === pickForm ? w.picks : 0; } };
  w.me = me;
  me.dismount = () => { ++w.dismounts; };
  w.character = { mountPolicy: 1, unlocks: { locks: 2, ride: 1 } };
  storage.ownerModelSet = true;
  storage.ownerModel = { thornswoodCharacter: w.character };
  const sp = { Game: { getPlayer: function () { return me; },
    getFormEx: function (id) { return id === 0xa ? pickForm : null; } },
    storage,
    Debug: { notification: text => w.notices.push(text) },
    Actor: { from: r => r.race ? r : null },
    Race: { getRace: name => name === 'HorseRace' ? { getFormID: () => 123 } : null },
    getMountInteraction: id => ({ rider: w.rider || 0, transitioning: false }),
    Ui: { isMenuOpen: function (name) { return w.menus[name] === true; } } };
  const controller = {
    on: function (ev, fn) { w.handlers[ev] = fn; },
    lookupListener: function () { return { lastInv: null, currentMountForView: () => w.mount }; },
    emitter: {
      on: function () { },
      emit: function (ev, arg) { if (ev === 'sendMessage') w.sent.push(arg); },
    },
  };
  new ActivationService(sp, controller);
  w.press = function (target) {
    w.handlers['activate']({ caster: me, target: target });
  };
  w.lockChanged = function (refr) { w.handlers['lockChanged']({ lockedObject: refr }); };
  w.menu = function (name, open) {
    w.menus[name] = open;
    w.handlers[open ? 'menuOpen' : 'menuClose']({ name: name });
  };
  // An item leaving (or reaching) this character's pack. The game's pack
  // already holds the change when the event comes.
  w.changed = function (baseId, count, to, from) {
    if (baseId === 0xa && (from === undefined || from === me)) { w.picks -= count; }
    if (baseId === 0xa && from !== undefined && from !== me && to === me) { w.picks += count; }
    w.handlers['containerChanged']({ oldContainer: from === undefined ? me : from, newContainer: to || null,
      baseObj: { getFormID: function () { return baseId; } }, numItems: count, uniqueID: 0, reference: null });
  };
  // The server's pack applied here: n picks taken away (an event follows,
  // after the count, as the game queues it) or given (addItemEx; the game's
  // event for an add has no old container and is not a pick that left).
  w.packTakes = function (n, eventLater) {
    PACK.packMoved(0xa, -n);
    w.picks -= n;
    const fire = function () {
      w.handlers['containerChanged']({ oldContainer: me, newContainer: null,
        baseObj: { getFormID: function () { return 0xa; } }, numItems: n, uniqueID: 0, reference: null });
    };
    if (eventLater) { return fire; }
    fire();
    return null;
  };
  w.packGives = function (n) { PACK.packMoved(0xa, n); w.picks += n; };
  return w;
}

const CHEST = 0x000e5f4d;
const DOOR = 0x0001a6c8;

// What the server says is shown here.
{
  const c = ref(CHEST, FormType.Container, false);
  dealt.length = 0;
  ModelApplyUtils.applyModelIsLocked(c, CHEST, true);
  yes('A1 a lock the server keeps shut is locked here with the game\'s own Lock',
    c.locked === true && c.lockCalls.length === 1 && c.lockCalls[0][1] === false);
  yes('A2 and its activation is set again for the lock, so the lockpicking game can come up',
    dealt.length === 1 && dealt[0] === CHEST);
  ModelApplyUtils.applyModelIsLocked(c, CHEST, true);
  yes('A3 said again while it is already locked here, nothing is done', c.lockCalls.length === 1 && dealt.length === 1);
  ModelApplyUtils.applyModelIsLocked(c, CHEST, false);
  yes('A4 a lock the server opened is opened here', c.locked === false && c.lockCalls.length === 2 && dealt.length === 2);
}
{
  const c = ref(CHEST + 1, FormType.Container, true);
  ModelApplyUtils.applyModelIsLocked(c, CHEST + 1, null);
  ModelApplyUtils.applyModelIsLocked(c, CHEST + 1, undefined);
  yes('A5 no lock from the server leaves the game\'s own as it is',
    c.locked === true && c.lockCalls.length === 0 &&
    ServerLocks.get(CHEST + 1, CHEST + 1) === null);
}

// A lock that opens here is told to the server.
{
  const w = rig();
  const c = ref(CHEST + 2, FormType.Container, false);
  ModelApplyUtils.applyModelIsLocked(c, CHEST + 2, true);
  c.locked = false; // the lockpicking game was won
  dealt.length = 0;
  w.lockChanged(c);
  yes('B1 a lock the server keeps shut that opened here is told to the server once',
    w.sent.length === 1 && w.sent[0].message.t === OPEN_LOCK && w.sent[0].message.refrId === CHEST + 2);
  yes('B2 reliably', w.sent[0] && w.sent[0].reliability === 'reliable');
  yes('B3 and the chest waits for the server again, now that it is open here', dealt.length === 1);

  w.press(c);
  const m = w.sent[1] && w.sent[1].message;
  yes('B4 a press on it carries the opening, in case it arrives before the OpenLock',
    !!m && m.t === ACTIVATE && m.data.target === CHEST + 2 && m.data.openedLock === true);
}
{
  const w = rig();
  const c = ref(CHEST + 3, FormType.Container, true);
  ModelApplyUtils.applyModelIsLocked(c, CHEST + 3, false); // the server opened it
  w.lockChanged(c);
  yes('C1 a lock the server opened itself is not told back to it', w.sent.length === 0);
  w.press(c);
  const m = w.sent[0] && w.sent[0].message;
  yes('C2 and a press on it is a plain press', !!m && m.t === ACTIVATE && !('openedLock' in m.data));
}
{
  const w = rig();
  const c = ref(CHEST + 4, FormType.Container, false);
  ModelApplyUtils.applyModelIsLocked(c, CHEST + 4, true);
  dealt.length = 0;
  w.lockChanged(c); // the Lock above raised it; still locked here
  yes('D1 a lock that shut here is not told to the server', w.sent.length === 0);
  yes('D2 but its activation is set again for it', dealt.length === 1);
  w.press(c);
  yes('D3 a press on a lock shut here is Skyrim\'s lockpicking, and the server is told nothing', w.sent.length === 0);
}
{
  const w = rig();
  const lever = ref(0x000aaaaa, FormType.Activator, false);
  dealt.length = 0;
  w.lockChanged(lever);
  yes('E1 a reference that is not a door or a container is left alone', w.sent.length === 0 && dealt.length === 0);
  const plain = ref(CHEST + 5, FormType.Container, false);
  w.lockChanged(plain);
  yes('E2 a lock the server keeps nothing of is not told to it', w.sent.length === 0);
}

// A lockpick that breaks in the lockpicking game (Thornswood #9463).
const PICKING = 'Lockpicking Menu';
const LOCKPICK = 0xa;
{
  const w = rig();
  const c = ref(CHEST + 6, FormType.Container, true);
  ModelApplyUtils.applyModelIsLocked(c, CHEST + 6, true);
  w.press(c);
  w.menu(PICKING, true);
  w.changed(LOCKPICK, 1);
  const m = w.sent[0] && w.sent[0].message;
  yes('P1 a pick that leaves the pack with nowhere to go in the lockpicking game is told to the server',
    w.sent.length === 1 && !!m && m.t === BREAK_LOCKPICK && m.count === 1);
  yes('P2 with the reference whose lock was being worked, reliably',
    !!m && m.refrId === CHEST + 6 && w.sent[0].reliability === 'reliable');
  w.changed(LOCKPICK, 1);
  yes('P3 every pick that breaks is told', w.sent.length === 2 && w.sent[1].message.count === 1);
  w.changed(0x0000000f, 5);
  w.changed(LOCKPICK, 1, { getFormID: function () { return 0x000e9999; } });
  w.changed(LOCKPICK, 1, w.me, { getFormID: function () { return 0x000e9999; } });
  yes('P4 gold, a pick put in a chest and a pick that arrived are not breaks', w.sent.length === 2);
  w.menu(PICKING, false);
  w.changed(LOCKPICK, 1);
  yes('P5 a pick that leaves once the menu is shut is not a break (the server\'s own inventory can take one)',
    w.sent.length === 2);
}
{
  const w = rig();
  w.menu(PICKING, true);
  w.changed(LOCKPICK, 1);
  yes('P6 with no locked reference pressed first, nothing is told', w.sent.length === 0);
  w.menu(PICKING, false);
  const d = ref(DOOR + 3, FormType.Door, true);
  w.press(d);
  w.menu('InventoryMenu', true);
  w.changed(LOCKPICK, 1);
  yes('P7 a pick that leaves in another menu is not a break', w.sent.length === 0);
  w.menu('InventoryMenu', false);
  w.menu(PICKING, true);
  w.changed(LOCKPICK, 2);
  yes('P8 the door pressed last is the one named, with every pick that broke at once',
    w.sent.length === 1 && w.sent[0].message.refrId === DOOR + 3 && w.sent[0].message.count === 2);
  w.menu(PICKING, false);
  yes('P9 a close after every break was heard tells nothing more', w.sent.length === 1);
}
// The last pick breaks and the menu shuts before the game says so (#8598).
{
  const w = rig();
  const c = ref(CHEST + 7, FormType.Container, true);
  ModelApplyUtils.applyModelIsLocked(c, CHEST + 7, true);
  w.press(c);
  w.picks = 2;
  w.menu(PICKING, true);
  w.changed(LOCKPICK, 1);
  w.picks -= 1;
  w.menu(PICKING, false);
  yes('P10 the last pick, gone from the pack when the menu shut, is told at the close',
    w.sent.length === 2 && w.sent[1].message.t === BREAK_LOCKPICK && w.sent[1].message.count === 1 &&
    w.sent[1].message.refrId === CHEST + 7);
  w.handlers['containerChanged']({ oldContainer: w.me, newContainer: null,
    baseObj: { getFormID: function () { return LOCKPICK; } }, numItems: 1, uniqueID: 0, reference: null });
  yes('P11 and its containerChanged after the close is not told again', w.sent.length === 2);
  w.picks = 3;
  w.menu(PICKING, true);
  w.picks = 1;
  w.menu(PICKING, false);
  yes('P12 two picks that left with no event heard before the close are told as two',
    w.sent.length === 3 && w.sent[2].message.count === 2);
  w.menu(PICKING, true);
  w.menu(PICKING, false);
  yes('P13 a menu that shuts with every pick still carried tells nothing', w.sent.length === 3);
}
{
  const w = rig();
  w.picks = 1;
  w.menu(PICKING, true);
  w.picks = 0;
  w.menu(PICKING, false);
  yes('P14 with no locked reference pressed first, a close tells nothing', w.sent.length === 0);
}

// The server's copy of a reference this game drew has a local id that is
// used again for another one.
{
  const w = rig();
  const d = ref(0xff000a01, FormType.Door, false);
  ModelApplyUtils.applyModelIsLocked(d, 0xff000123, true);
  d.locked = false;
  w.lockChanged(d);
  yes('F1 a lock on the server\'s own reference is told by the server\'s id',
    w.sent.length === 1 && w.sent[0].message.refrId === 0xff000123);
  remoteOf[0xff000a01] = 0xff000789; // that local id now draws another one
  w.lockChanged(d);
  w.press(d);
  const m = w.sent[1] && w.sent[1].message;
  yes('F2 a local id used again for another reference is not taken for the old one\'s lock',
    w.sent.length === 2 && !!m && m.t === ACTIVATE && !('openedLock' in m.data));
}
{
  const w = rig();
  const door = ref(DOOR, FormType.Door, false);
  ModelApplyUtils.applyModelIsLocked(door, DOOR, true);
  door.locked = false; // a key opened it
  w.lockChanged(door);
  yes('G1 a door opened with its key here is told to the server too',
    w.sent.length === 1 && w.sent[0].message.refrId === DOOR);
}

// A placed reference the server holds as the plugins place it is not sent.
function loadCell(refs) {
  const cell = {
    getNumRefs: function (type) { return refs.filter(function (r) { return r.type === type; }).length; },
    getNthRef: function (i, type) { return refs.filter(function (r) { return r.type === type; })[i]; },
  };
  ObjectReferenceEx.dealWithPlacedRefs(cell);
}
{
  const w = rig();
  const chest = ref(0x000e0001, FormType.Container, true);
  const open = ref(0x000e0002, FormType.Container, false);
  const lever = ref(0x000e0003, FormType.Activator, true);
  loadCell([chest, open, lever]);
  yes('H1 a placed chest the server never sent, loaded locked, is noted as locked on the server',
    ServerLocks.get(chest.id, chest.id) === true);
  yes('H2 one loaded open, and anything that is not a door or a container, is not noted',
    ServerLocks.get(open.id, open.id) === undefined && ServerLocks.get(lever.id, lever.id) === undefined);
  chest.locked = false; // picked
  w.lockChanged(chest);
  yes('H3 so picking it tells the server', w.sent.length === 1 && w.sent[0].message.refrId === chest.id);
}
{
  const told = ref(0x000e0004, FormType.Container, false);
  ModelApplyUtils.applyModelIsLocked(told, told.id, false); // the server opened it
  const held = ref(0x000e0005, FormType.Door, true);
  ModelApplyUtils.applyModelIsLocked(held, held.id, null); // no lock on the server
  told.locked = true; // say something locked it here since
  loadCell([told, held]);
  yes('H4 what the server said is not taken back as the cell loads',
    ServerLocks.get(told.id, told.id) === false && ServerLocks.get(held.id, held.id) === null);
  const w = rig();
  held.locked = false; // something here opened the game's own lock
  w.lockChanged(held);
  yes('H5 a lock the server keeps nothing of is never told to it', w.sent.length === 0);
}

// A latch: this half of a load door opens from its side while its lock is
// shut, and leaves it shut (MpObjectReference::HasLockLatch).
{
  const w = rig();
  const inside = ref(DOOR + 1, FormType.Door, false);
  dealt.length = 0;
  ModelApplyUtils.applyModelIsLocked(inside, DOOR + 1, true);
  ModelApplyUtils.applyModelLockLatch(inside, DOOR + 1, true);
  yes('L1 a latch the server says is noted, and the activation is set again for it',
    ServerLocks.latched(DOOR + 1, DOOR + 1) && ServerLocks.latched(DOOR + 1) && dealt.length === 2);
  ModelApplyUtils.applyModelLockLatch(inside, DOOR + 1, true);
  yes('L2 said again, nothing is done', dealt.length === 2);
  w.press(inside);
  const m = w.sent[0] && w.sent[0].message;
  yes('L3 a press on the latched half, locked here, goes to the server, carrying no opening',
    w.sent.length === 1 && !!m && m.t === ACTIVATE && m.data.target === DOOR + 1 && !('openedLock' in m.data));
  ModelApplyUtils.applyModelLockLatch(inside, DOOR + 1, false);
  w.press(inside);
  yes('L4 without its latch, a locked half is Skyrim\'s lockpicking again', w.sent.length === 1 &&
    !ServerLocks.latched(DOOR + 1));
  ModelApplyUtils.applyModelLockLatch(inside, DOOR + 1, true);
  yes('L5 a latch for the server\'s id is not taken for another reference the local id names',
    !ServerLocks.latched(DOOR + 1, 0xff000999));
}
{
  // The real dealWithRef, which sets the game's activation block.
  const base = { getType: function () { return FormType.Door; }, getFormID: function () { return 0x0001a6ca; } };
  const d = ref(DOOR + 2, FormType.Door, true);
  d.getBaseObject = function () { return base; };
  d.blockActivation = function (v) { d.blocked = v; };
  realDealWithRef(d, base);
  yes('L6 a locked door is left unblocked, so the lockpicking game comes up', d.blocked === false);
  ServerLocks.setLatch(DOOR + 2, DOOR + 2, true);
  realDealWithRef(d, base);
  yes('L7 a latched one stays blocked, so its press is the server\'s', d.blocked === true);
}

// The server's pack applied while the lockpicking game is open (#9544).
// Measured on Main, 18 December: every pack the server sent took one pick
// away here, and each was told as a break, one a second and a half.
{
  const w = rig();
  const c = ref(CHEST + 9, FormType.Container, true);
  ModelApplyUtils.applyModelIsLocked(c, CHEST + 9, true);
  w.press(c);
  w.picks = 12;
  w.menu(PICKING, true);
  w.changed(LOCKPICK, 1);
  yes('Q1 a pick that breaks is told', w.sent.length === 1);
  w.packGives(1);              // a pack sent before the spend hands it back
  for (let i = 0; i < 8; i++) { w.packTakes(1); }   // each spend's pack takes one
  yes('Q2 the picks the server\'s pack takes away are not told as breaks', w.sent.length === 1);
  const late = w.packTakes(1, true);
  w.changed(LOCKPICK, 1);      // a real break whose event comes before the pack's
  late();
  yes('Q3 a break between a pack\'s take and its event is told once, and the take not at all',
    w.sent.length === 2 && w.sent[1].message.count === 1);
  w.packGives(1);
  w.packTakes(1);
  w.picks -= 1;                // the last break, its event after the close
  w.menu(PICKING, false);
  yes('Q4 at the close the pack\'s moves are left out of the picks that went unheard',
    w.sent.length === 3 && w.sent[2].message.count === 1);
}
{
  const w = rig();
  const c = ref(CHEST + 10, FormType.Container, true);
  ModelApplyUtils.applyModelIsLocked(c, CHEST + 10, true);
  w.packTakes(2);              // outside any menu
  w.press(c);
  w.menu(PICKING, true);
  w.changed(LOCKPICK, 1);
  yes('Q5 a take outside the menu is matched with its own event, so a later break is still told',
    w.sent.length === 1 && w.sent[0].message.count === 1);
  w.menu(PICKING, false);
}

// Thornswood #9672. A lock's level a script on the server set (Odin's Latch
// Crack lowers the locks around its caster) is given to this game's copy of
// the lock, so its lockpicking is as hard as the server's lock.
{
  const c = ref(CHEST + 11, FormType.Container, true);
  c.level = 75;
  c.levelCalls = [];
  c.getLockLevel = function () { return c.level; };
  c.setLockLevel = function (v) { c.levelCalls.push(v); c.level = v; };
  ModelApplyUtils.applyModelLockLevel(c, undefined);
  yes('R1 a lock that keeps its plugin\'s level is left as this game loaded it', c.levelCalls.length === 0 && c.level === 75);
  ModelApplyUtils.applyModelLockLevel(c, 50);
  yes('R2 a level the server set is given to the lock here', c.levelCalls.length === 1 && c.level === 50);
  ModelApplyUtils.applyModelLockLevel(c, 50);
  yes('R3 said again while it is already that level here, nothing is done', c.levelCalls.length === 1);
  ModelApplyUtils.applyModelLockLevel(c, 2.5);
  yes('R4 a level that is not a whole number is not set', c.levelCalls.length === 1 && c.level === 50);
}

// Thornswood #11279. An untrained character never gets Skyrim's minigame.
// Send an ordinary press so the server can still use a key on either half.
{
  const w = rig();
  const door = ref(DOOR + 50, FormType.Door, true);
  const chest = ref(CHEST + 50, FormType.Container, true);
  const both = [door, chest];
  delete w.character.unlocks;
  globalThis.thornswoodPaidUnlocks = { locks: 2, ride: 1 };
  RealObjectReferenceEx.dealWithRef = realDealWithRef;
  both.forEach(r => { visible.set(r.id, r); realDealWithRef(r, r.getBaseObject()); });
  yes('S1 last character’s skills do not open a minigame before this character loads', both.every(r => r.blocked));
  w.press(door);
  yes('a lock before skill data gives one loading notice without sending a request',
    !w.sent.length && w.notices.join() === 'Character skills are loading.');
  w.notices.length = w.sent.length = 0;
  w.character.unlocks = {};
  w.handlers.update();
  yes('S2 late skill data blocks picking the door and chest already here', both.every(r => r.blocked));
  both.forEach(w.press);
  yes('S3 the server can still check a key, with no claim of a pick and no duplicate notice',
    w.sent.length === 2 && w.sent.every(x => x.message.t === ACTIVATE && !x.message.data.openedLock) && !w.notices.length);
  w.menu(PICKING, true);
  w.changed(LOCKPICK, 1);
  w.menu(PICKING, false);
  yes('S4 a denied press never starts billing for picks', !w.sent.some(x => x.message.t === BREAK_LOCKPICK));
  const grate = ref(0xa577d, FormType.Door, true);
  visible.set(grate.id, grate);
  realDealWithRef(grate, grate.getBaseObject());
  yes('S5 a newly loaded grate is blocked before the first press', grate.blocked === true);
  ServerLocks.setLatch(door.id, door.id, true);
  w.character.unlocks.locks = 2;
  w.handlers.update();
  yes('S6 learning Pick locks in place frees both locks but preserves the inside latch',
    !grate.blocked && !chest.blocked && door.blocked);
  delete w.character.unlocks;
  realDealWithRef(grate, grate.getBaseObject());
  yes('a lock arriving before the next owner sees no skills', grate.blocked);
  w.character.unlocks = {locks:2};
  w.handlers.update();
  yes('late skills free a lock even if the last owner also had the skill', !grate.blocked);
  w.sent.length = 0;
  w.press(grate);
  w.menu(PICKING, true);
  w.changed(LOCKPICK, 1);
  w.menu(PICKING, false);
  yes('S7 a trained character pays only for actual breaks',
    w.sent.length === 1 && w.sent[0].message.t === BREAK_LOCKPICK && w.sent[0].message.refrId === grate.id);
  w.sent.length = 0;
  w.press(grate);
  w.menu(PICKING, true);
  storage.ownerModel = {thornswoodCharacter: {unlocks: {locks:2}}};
  w.changed(LOCKPICK, 1);
  w.menu(PICKING, false);
  yes('a menu opened on one character cannot spend the next character’s picks', !w.sent.length);
  storage.ownerModelSet = false;
  w.handlers.update();
  w.press(grate);
  yes('disconnect invalidates existing locks even if the last snapshot is still in storage',
    grate.blocked && chest.blocked && w.notices.join() === 'Character skills are loading.');
  storage.ownerModel = { thornswoodCharacter: { unlocks: { locks: '2' } } };
  storage.ownerModelSet = true;
  w.handlers.update();
  yes('S8 a new character with no numeric unlock cannot reuse the last one', grate.blocked && chest.blocked);
  const keyed = ref(DOOR + 53, FormType.Door, true);
  keyed.getLockLevel = () => 255;
  realDealWithRef(keyed, keyed.getBaseObject());
  yes('S9 a key-only lock keeps its own prompt', !keyed.blocked);
  keyed.setLockLevel = level => { keyed.getLockLevel = () => level; };
  ModelApplyUtils.applyModelLockLevel(keyed, 25);
  yes('S10 when a guard changes a key-only lock to Apprentice, the skill is needed', keyed.blocked);
  const lever = ref(DOOR + 54, FormType.Activator, true);
  realDealWithRef(lever, lever.getBaseObject());
  yes('S11 a locked activator is not a pickable door or chest', !lever.blocked);
  delete globalThis.thornswoodPaidUnlocks;
  visible.clear();
}

// Thornswood #11283. Only an actual unoccupied riding horse needs Ride.
{
  const w = rig(), horse = ref(0xff000a01, FormType.NPC, false);
  horse.race = 123;
  horse.getRace = () => ({ getFormID: () => horse.race });
  horse.isDead = () => false;
  globalThis.thornswoodPaidUnlocks = { ride: 1 };
  delete storage.ownerModel;
  w.press(horse);
  yes('a horse before the new character arrives gives only a loading notice',
    w.notices.join() === 'Character skills are loading.' && !w.sent.length);
  w.notices.length = w.sent.length = 0;
  w.character.unlocks = {};
  storage.ownerModel = { thornswoodCharacter: w.character };
  w.press(horse);
  yes('T1 a missing riding skill gives a single prompt and sends no mount request',
    w.notices.join() === 'Horse riding skill required.' && !w.sent.length);
  w.notices.length = w.sent.length = 0;
  horse.race = 456;
  w.press(horse);
  w.press(ref(DOOR + 60, FormType.NPC, false));
  yes('T2 carriage horses and the driver keep their normal interaction', w.sent.length === 2 && !w.notices.length);
  horse.race = 123;
  w.mount = horse.id;
  w.press(horse);
  yes('T3 getting off remains possible without the skill', w.dismounts === 1 && !w.notices.length);
  w.mount = 0;
  w.sent.length = 0;
  w.rider = 1234;
  w.press(horse);
  yes('an occupied horse never issues a skill prompt or a mount request', !w.sent.length && !w.notices.length);
  w.rider = 0;
  w.character.mountTest = { ride: true };
  w.press(horse);
  yes('an obsolete riding test flag does not grant a skill', !w.sent.length &&
    w.notices.join() === 'Horse riding skill required.');
  w.notices.length = w.sent.length = 0;
  delete w.character.mountTest;
  w.character.mountPolicy = 0;
  w.press(horse);
  yes('an unavailable riding policy never sends an unconfirmed mount attempt',
    !w.sent.length && w.notices.join() === 'Character skills are loading.');
  w.notices.length = w.sent.length = 0;
  w.character.mountPolicy = 1;
  w.character.unlocks.ride = 1;
  w.press(horse);
  yes('T4 a newly purchased ride skill takes effect on the very next press',
    w.sent.length === 1 && !w.notices.length);
  storage.ownerModelSet = false;
  w.sent.length = 0;
  w.press(horse);
  yes('a disconnected owner cannot mount with the last snapshot', !w.sent.length &&
    w.notices.join() === 'Character skills are loading.');
  delete globalThis.thornswoodPaidUnlocks;
}

console.log('');
console.log(pass + ' passed, ' + fail + ' failed');
process.exit(fail ? 1 : 0);
