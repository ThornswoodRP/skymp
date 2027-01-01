'use strict';
// Thornswood #11257. Drive the game's queued containerChanged callbacks through
// the real pack reader, activation, owner snapshot and outgoing packet paths.
const assert = require('node:assert/strict');
const { EventEmitter } = require('node:events');
const fs = require('node:fs');
const path = require('node:path');
const ts = require('typescript');

const events = new EventEmitter();
const packets = [];
const pc = {
  getFormID: () => 0x14, getBaseObject: () => ({ getFormID: () => 7 }),
  is3DLoaded: () => true, getRace: () => null, getParentCell: () => null, getWorldSpace: () => null,
  getPositionX: () => 0, getPositionY: () => 0, getPositionZ: () => 0,
};
const chest = id => ({ getFormID: () => id, getOpenState: () => 0, isLocked: () => false });
const a = chest(101), b = chest(102);
const linen = 23, bread = 34, bound = 45;
let rows;
const sp = {
  Actor: { from: () => null },
  storage: {}, on() {}, once: (event, run) => events.once('sky:' + event, run), printConsole() {},
  Game: {
    getPlayer: () => pc,
    getFormEx: id => ({ getName: () => id === linen ? 'Linen' : 'Bread', hasKeyword: () => id === bound }),
  },
  Keyword: { getKeyword: k => k }, Ammo: { from: () => null },
  Weapon: { from: () => ({ getEnchantmentValue: () => 100 }) },
  getContainer: () => [],
  getExtraContainerChanges: () => rows,
  mpClientPlugin: {
    send(json, reliable) {
      assert.equal(reliable, true);
      const msg = JSON.parse(json);
      if (msg.t !== MsgType.Activate) packets.push(msg);
    },
  },
};
const imports = {
  skyrimPlatform: sp,
  '../../logging': { logTrace() {}, logError(_self, msg) { assert.fail(msg); } },
  '../../view/worldViewMisc': { localIdToRemoteId: id => id === 0x14 ? id : id + 1000 },
  '../../view/serverLocks': { ServerLocks: { latched: () => false, get: () => false } },
};
function load(file, key) {
  const source = fs.readFileSync(path.join(__dirname, 'src', file + '.ts'), 'utf8');
  const js = ts.transpileModule(source, {
    compilerOptions: { target: ts.ScriptTarget.ES2020, module: ts.ModuleKind.CommonJS },
  }).outputText;
  const out = {};
  new Function('exports', 'require', js)(out, name => imports[name] || {});
  if (key) imports[key] = out;
  return out;
}
const { MsgType } = load('messages', '../../messages');
load('features/paidUnlocks', '../../features/paidUnlocks');
load('sync/inventory', '../../sync/inventory');
const services = new Map();
const controller = {
  on: (...args) => events.on(...args), emitter: events, lookupListener: type => services.get(type),
};
function service(name) {
  const mod = load('services/services/' + name, './' + name);
  const Type = mod[name[0].toUpperCase() + name.slice(1)];
  const instance = new Type(sp, controller);
  services.set(Type, instance);
  return instance;
}
load('services/services/clientListener', './clientListener');
const last = service('lastInvService');
service('sweetTaffySweetCantDropService');
service('remoteServer');
service('networkingService');
service('activationService');
service('containersService');

const plain = (count, baseId = bread) => ({ baseId, countDelta: count });
const named = (name, count = 1, ...extras) => ({
  baseId: linen, countDelta: count,
  extendDataList: [[{ type: 'TextDisplayData', name }, { type: 'Count', count }, ...extras]],
});
const red = named('Red'), blue = named('Blue');
function open(box, contents) {
  rows = contents;
  events.emit('activate', { caster: pc, target: box });
}
function notify(box, put, contents, baseId = linen) {
  rows = contents;
  events.emit('containerChanged', {
    oldContainer: put ? pc : box, newContainer: put ? box : pc,
    baseObj: { getFormID: () => baseId }, numItems: 1, uniqueID: 0,
  });
  return packets.splice(0);
}
function owner(inventory) {
  events.emit('setInventoryMessage', { message: { inventory } });
  events.emit('sky:update');
}
const put = { t: MsgType.PutItem, target: 1101, baseId: linen, count: 1 };
const take = { ...put, t: MsgType.TakeItem };
let passed = 0;
function test(name, run) {
  rows = []; packets.length = 0; last.lastInv = undefined; delete sp.storage.pcInv;
  try {
    run();
    ++passed;
    console.log('PASS', name);
  } catch (e) {
    console.error('FAIL', name, e);
    process.exitCode = 1;
  }
}

test('successive named puts and a duplicate notification', () => {
  open(a, [red, blue]);
  assert.deepEqual(notify(a, true, [blue]), [{ ...put, name: 'Red' }]);
  assert.deepEqual(notify(a, true, []), [{ ...put, name: 'Blue' }]);
  assert.deepEqual(notify(a, true, []), []);
});
test('successive takes and a partial return of the same named stack', () => {
  open(a, []);
  assert.deepEqual(notify(a, false, [red]), [{ ...take, name: 'Red' }]);
  assert.deepEqual(notify(a, false, [named('Red', 3)]), [{ ...take, name: 'Red', count: 2 }]);
  assert.deepEqual(notify(a, true, [red]), [{ ...put, name: 'Red', count: 2 }]);
});
test('plain and named copies of one base move independently in both directions', () => {
  const pair = plain(2, linen);
  open(a, [red, pair]);
  assert.deepEqual(notify(a, true, [pair]), [{ ...put, name: 'Red' }]);
  assert.deepEqual(notify(a, false, [blue, pair]), [{ ...take, name: 'Blue' }]);
  assert.deepEqual(notify(a, true, [blue]), [{ ...put, count: 2 }]);
  assert.deepEqual(notify(a, false, [blue, pair]), [{ ...take, count: 2 }]);
  assert.deepEqual(notify(a, false, [blue, pair]), []);
});
test('same-frame changes go out together once, including a plain stack', () => {
  open(a, [red, blue, plain(4)]);
  const now = [plain(2)];
  assert.deepEqual(notify(a, true, now), [
    { ...put, name: 'Red' }, { ...put, name: 'Blue' }, { ...put, baseId: bread, count: 2 },
  ]);
  assert.deepEqual(notify(a, true, now, bread), []);
  assert.deepEqual(notify(a, true, now), []);
  assert.deepEqual(notify(a, true, [plain(1)], bread), [{ ...put, baseId: bread }]);
});
test('extra fields identify the moved copy, including zero charge', () => {
  const used = named('Red', 1, { type: 'Ownership', ownerId: 77 }, { type: 'WornLeft' },
    { type: 'Charge', charge: 0 });
  const other = named('Red', 1, { type: 'Ownership', ownerId: 77 }, { type: 'WornLeft' },
    { type: 'Charge', charge: 14 });
  const moved = { name: 'Red', owner: 77, wornLeft: true, chargePercent: 0 };
  open(a, [red, used, other]);
  assert.deepEqual(notify(a, true, [red, other]), [{ ...put, ...moved }]);
  assert.deepEqual(notify(a, false, [red, other, used]), [{ ...take, ...moved }]);
});
test('the default display name stays off the wire and forbidden puts stay blocked', () => {
  open(a, [named('Linen'), plain(1, bound)]);
  assert.deepEqual(notify(a, true, []), [put]);
  assert.deepEqual(notify(a, true, []), []);
});
test('owner fallback remains authoritative, even on a plain take', () => {
  const inventory = { entries: [{ baseId: bread, count: 1 }] };
  owner(inventory);
  assert.equal(sp.storage.pcInv, inventory);
  assert.deepEqual(notify(a, false, [plain(2)], bread), [{ ...take, baseId: bread }]);
  assert.deepEqual(inventory.entries, [{ baseId: bread, count: 1 }]);
  assert.deepEqual(notify(a, false, [plain(3)], bread), [{ ...take, baseId: bread }]);
});
test('a delayed owner acknowledgement does not roll back the observed pack', () => {
  open(a, [red, blue]);
  assert.deepEqual(notify(a, true, [blue]), [{ ...put, name: 'Red' }]);
  owner({ entries: ['Red', 'Blue'].map(name => ({ baseId: linen, name, count: 1 })) });
  assert.deepEqual(notify(a, true, []), [{ ...put, name: 'Blue' }]);
});
test('a fresh pack on the next chest includes changes between visits', () => {
  open(a, [red]);
  assert.deepEqual(notify(a, true, []), [{ ...put, name: 'Red' }]);
  owner({ entries: [{ baseId: linen, count: 1, name: 'Blue' }, { baseId: bread, count: 4 }] });
  open(b, [blue, plain(4)]);
  assert.deepEqual(notify(b, true, [blue, plain(4)]), []);
  assert.deepEqual(notify(b, false, [blue, red, plain(4)]), [{ ...take, target: 1102, name: 'Red' }]);
  assert.deepEqual(notify(b, true, [red, plain(4)]), [{ ...put, target: 1102, name: 'Blue' }]);
});
test('a second activation inside a send keeps its fresh pack and target', () => {
  open(a, [plain(2)]);
  events.once('sendMessage', () => open(b, [blue, plain(4)]));
  assert.deepEqual(notify(a, true, [plain(1)], bread), [{ ...put, baseId: bread }]);
  assert.deepEqual(notify(a, true, [blue, plain(4)], bread), []);
  assert.deepEqual(notify(b, true, [plain(4)]), [{ ...put, target: 1102, name: 'Blue' }]);
});
console.log(passed + ' storage transfer checks passed');
