'use strict';
// Thornswood #11252. Feed the actual packet listeners while the cell loads.
// The next update can see a plant that the previous one could not resolve.
const assert = require('node:assert/strict');
const { EventEmitter } = require('node:events');
const fs = require('node:fs');
const path = require('node:path');
const ts = require('typescript');

function load(file, imports) {
  const text = fs.readFileSync(path.join(__dirname, 'src', file + '.ts'), 'utf8');
  const js = ts.transpileModule(text, {
    compilerOptions: { target: ts.ScriptTarget.ES2020, module: ts.ModuleKind.CommonJS },
  }).outputText;
  const out = {};
  new Function('exports', 'require', js)(out, key => imports[key] || {});
  return out;
}

const plant = 0x3002;
const slot = 7;
const events = new EventEmitter();
const frames = [];
const visible = new Map();
const reads = [];
const errors = [];
const sp = {
  on() {},
  once(name, run) { assert.equal(name, 'update'); frames.push(run); },
  Game: {
    getFormEx(id) { reads.push(id); return visible.get(id); },
    quitToMainMenu() { errors.push('quit'); },
  },
  FormType: { Tree: 38, Flora: 39 },
  ObjectReference: { from: value => value },
  storage: { worldModel: { forms: [], playerCharacterFormIdx: -1 }, idManager: () => {} },
};
const model = load('view/modelApplyUtils', {
  skyrimPlatform: sp,
  './serverLocks': { ServerLocks: { set() {}, latched: () => false } },
});
const { RemoteServer } = load('services/services/remoteServer', {
  skyrimPlatform: sp,
  './clientListener': { ClientListener: class {} },
  '../../view/modelApplyUtils': model,
  '../../view/worldViewMisc': { getViewFromStorage: () => null },
  '../../lib/idManager': load('lib/idManager', {}),
  '../../extensions/objectReferenceEx': { ObjectReferenceEx: { dealWithRef() {} } },
  '../../logging': { logTrace() {}, logError(_self, message) { errors.push(message); } },
});
const server = new RemoteServer(sp, { emitter: events, on() {} });

function frame() { frames.splice(0).forEach(run => run()); }
function drain() {
  for (let i = 0; frames.length && i < 250; ++i) frame();
  assert.equal(frames.length, 0, 'no poll left behind');
}
function show(harvested = false, id = plant) {
  const ref = {
    harvested, disabled: false, changes: [], visits: 0,
    getFormID: () => id, getBaseObject: () => ({ getType: () => sp.FormType.Flora, getFormID: () => 8 }),
    isDeleted: () => false, isHarvested: () => ref.harvested, isDisabled: () => ref.disabled,
    getCurrentDestructionStage: () => 0,
    setOpen() { ref.visits++; },
    setHarvested(flag) { ref.changes.push(flag); ref.harvested = flag; },
    disable() { ref.disabled = true; }, enable() { ref.disabled = false; },
  };
  visible.set(id, ref);
  return ref;
}
function create(isHarvested, idx = slot, refrId = plant, extra = {}) {
  events.emit('createActorMessage', { message: { idx, refrId, props: { isHarvested, ...extra } } });
}
function set(value, idx = slot, refrId = plant, propName = 'isHarvested') {
  events.emit('updatePropertyMessage', { message: { idx, refrId, propName, dataDump: JSON.stringify(value) } });
}

let passed = 0;
function test(name, run) {
  frames.length = reads.length = errors.length = 0;
  visible.clear();
  events.emit('connectionAccepted');
  try {
    run();
    assert.equal(frames.length, 0);
    console.log('PASS', name);
    passed++;
  } catch (e) {
    console.error('FAIL', name, e.message);
    process.exitCode = 1;
  }
}

test('a harvest received before the plant is visible survives the delayed create', () => {
  create(false); frame(); set(true); frame();
  const p = show(); drain();
  assert.equal(p.harvested, true);
  assert.equal(p.visits, 1, 'the other creation work still ran');
  assert.deepEqual(errors, []);
});
test('regrowth wins even if the update can see the plant before the older create callback', () => {
  create(true); frame();
  const p = show(true); set(false); drain();
  assert.deepEqual(p.changes, [false]);
});
test('several updates before the first frame apply only the last pair of flags', () => {
  const p = show();
  create(false, slot, plant, { disabled: true });
  set(true); set(false); set(true);
  frame();
  assert.deepEqual(p.changes, [true]);
  assert.equal(p.disabled, true);
  assert.equal(reads.length, 1);
  set(false); frame();
  assert.equal(p.harvested, false);
  assert.equal(p.disabled, true);
  set(false, slot, plant, 'isDisabled'); frame();
  assert.equal(p.disabled, false);
});
test('a first update without a create (#6253) reaches the plant when it appears', () => {
  set(true); frame();
  const p = show(); drain();
  assert.equal(p.harvested, true);
  assert.equal(p.visits, 0, 'no invented creation');
});
test('a create without props leaves both existing flags untouched', () => {
  const p = show(true); p.disabled = true;
  events.emit('createActorMessage', { message: { idx: slot, refrId: plant } });
  drain();
  assert.deepEqual(p.changes, []);
  assert.equal(p.disabled, true);
  assert.equal(p.visits, 0);
});
test('a create without props still carries a harvest received during the load', () => {
  events.emit('createActorMessage', { message: { idx: slot, refrId: plant } });
  frame(); set(true); frame();
  const p = show(); drain();
  assert.deepEqual(p.changes, [true]);
  assert.equal(p.visits, 0);
});
test('an explicit regrowth on an empty create is different from no flag at all', () => {
  events.emit('createActorMessage', { message: { idx: slot, refrId: plant } });
  frame(); set(false); frame();
  const p = show(true); drain();
  assert.deepEqual(p.changes, [false]);
});
test('an earlier visit cannot overwrite a new one with the same server index', () => {
  create(true); frame();
  const p = show(); create(false); drain();
  assert.deepEqual(p.changes, []);
  assert.equal(p.visits, 1);
});
test('an update for the old index cannot change the replacement', () => {
  create(true); frame(); create(false, slot + 1);
  const p = show(); drain();
  set(true); drain();
  assert.deepEqual(p.changes, []);
  set(true, slot + 1); drain();
  assert.equal(p.harvested, true);
});
test('reusing an index for another plant retires the earlier pending load', () => {
  create(true); frame(); create(true, slot, plant + 1);
  const old = show(), next = show(false, plant + 1); drain();
  assert.equal(old.visits, 0);
  assert.equal(next.harvested, true);
});
function createDoor() {
  events.emit('createActorMessage', { message: {
    idx: slot, refrId: plant + 1, baseRecordType: 'DOOR', props: {}, customPropsJsonDumps: [],
  } });
}
test('late packets for a plant do not follow its index into a normal door view', () => {
  create(true); frame(); createDoor();
  const p = show(); set(true); drain();
  events.emit('destroyActorMessage', { message: { idx: slot, refrId: plant + 1 } });
  assert.deepEqual(sp.storage.worldModel.forms, []);
  assert.deepEqual(p.changes, []);
});
test('a late destroy cannot erase a door which reused the plant index', () => {
  create(true); frame(); createDoor();
  events.emit('destroyActorMessage', { message: { idx: slot, refrId: plant } });
  drain();
  assert.equal(sp.storage.worldModel.forms[0]?.refrId, plant + 1);
  events.emit('destroyActorMessage', { message: { idx: slot, refrId: plant + 1 } });
});
test('a stale plant destroy cannot remove a dynamic form or a placed actor with the same low id', () => {
  for (const id of [0xff003002, 0x100000000 + plant]) {
    create(true); frame();
    events.emit('createActorMessage', { message: {
      idx: slot, refrId: id, customPropsJsonDumps: [], transform: { pos: [0, 0, 0], rot: [0, 0, 0], worldOrCell: 60 },
    } });
    events.emit('destroyActorMessage', { message: { idx: slot, refrId: plant } });
    drain();
    assert.equal(sp.storage.worldModel.forms[0]?.refrId, id);
    events.emit('destroyActorMessage', { message: { idx: slot, refrId: id } });
    assert.deepEqual(sp.storage.worldModel.forms, []);
    assert.equal(server.getIdManager().getId(slot), -1);
  }
});
test('an explicit destroy on an older server retires a pending placed reference', () => {
  create(true); frame();
  events.emit('destroyActorMessage', { message: { idx: slot, refrId: plant } });
  const p = show(); drain();
  assert.equal(p.visits, 0);
  assert.deepEqual(errors, []);
});
test('a late destroy for an old index does not cancel the same plant on a new index', () => {
  create(false); frame(); create(true, slot + 1);
  events.emit('destroyActorMessage', { message: { idx: slot, refrId: plant } });
  const p = show(); drain();
  assert.equal(p.harvested, true);
  assert.deepEqual(errors, []);
});
test('a deleted plant is never changed', () => {
  const p = show(); p.isDeleted = () => true;
  create(true); drain();
  assert.equal(p.visits, 0);
  assert.deepEqual(p.changes, []);
});
test('a disconnected stream cannot write even if the same reference is visible again', () => {
  create(true); frame(); events.emit('connectionDisconnect');
  const p = show(); drain();
  assert.equal(p.visits, 0);
  assert.equal(reads.length, 1);
});
test('leaving for observation also cancels an update already waiting for the next frame', () => {
  const p = show(); set(true); server.suspendForDetachedObservation(); drain();
  assert.equal(p.harvested, false);
});
test('reconnecting forgets the previous disabled flag before an update-only visit', () => {
  const p = show();
  create(false, slot, plant, { isDisabled: true }); frame();
  assert.equal(p.disabled, true);
  events.emit('connectionAccepted');
  set(true, slot + 1); frame();
  assert.equal(p.harvested, true);
  assert.equal(p.disabled, false);
});
test('an ordinary visit applies a later pick and regrowth on the next frame', () => {
  const p = show();
  create(false); frame();
  set(true); frame(); set(false); frame();
  assert.deepEqual(p.changes, [true, false]);
  assert.equal(p.visits, 1);
});
test('a vanished plant stops at the existing limit and a subsequent change can still apply', () => {
  create(false); set(true); drain();
  assert.equal(reads.length, 120);
  assert.equal(errors.length, 1);
  const p = show(true); set(false); frame();
  assert.equal(p.harvested, false);
});
console.log(passed + ' placed harvest checks passed');
