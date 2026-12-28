// node skymp5-client/test-8899-fall-health.js
// Feed the real TypeScript sender a platform event before a frame, then
// inspect the JSON the real NetworkingService hands the client plugin.
'use strict';
const assert = require('node:assert/strict');
const { EventEmitter } = require('node:events');
const fs = require('node:fs');
const path = require('node:path');
const ts = require('typescript');

function load(file, imports = {}) {
  const text = fs.readFileSync(path.join(__dirname, 'src', file + '.ts'), 'utf8');
  const js = ts.transpileModule(text, { compilerOptions: {
    target: ts.ScriptTarget.ES2019, module: ts.ModuleKind.CommonJS,
  } }).outputText;
  const exports = {};
  new Function('exports', 'require', js)(exports, key => {
    assert.ok(imports[key], 'missing dependency ' + key);
    return imports[key];
  });
  return exports;
}

class RemoteServer {}
class DeathService {}
class SinglePlayerService {}
class MagicSyncService {}

// Use the actual transition guard, with only the position and loading
// state supplied by this test. The rest of RemoteServer owns the game.
const remoteText = fs.readFileSync(path.join(__dirname, 'src/services/services/remoteServer.ts'), 'utf8');
const remoteSource = ts.createSourceFile('remoteServer.ts', remoteText, ts.ScriptTarget.Latest, true);
const remoteClass = remoteSource.statements.find(s => ts.isClassDeclaration(s) && s.name.text === 'RemoteServer');
const guards = remoteClass.members.filter(m => m.body &&
  ['getCarriedOutTeleportSeq', 'extractUpdatePropertyMessageData', 'onUpdatePropertyMessage'].includes(m.name?.text));
const guardJs = ts.transpileModule('class Arrival { ' + guards.map(m => m.getText(remoteSource)).join('\n') + ' }', {
  compilerOptions: { target: ts.ScriptTarget.ES2019 },
}).outputText;
const makeGuard = new Function('storage', 'Game', 'Ui', 'carriedOutTeleportSeqKey',
  guardJs + '\nreturn new Arrival();');
const messages = load('messages');
const stubs = {
  './clientListener': { ClientListener: class {} },
  './remoteServer': { RemoteServer },
  './deathService': { DeathService },
  './singlePlayerService': { SinglePlayerService },
  './magicSyncService': { MagicSyncService },
  '../../messages': messages,
  '../../logging': { logTrace() {} },
  '../../lib/errors': {},
  '../../extensions/objectReferenceEx': { ObjectReferenceEx: {
    getWorldOrCell: actor => actor.worldOrCell, getPos: actor => actor.pos,
  } },
  '../../view/worldViewMisc': {},
  '../../view/hostAttempts': { nextHostAttempt() {} },
  '../../sync/actorvalues': load('sync/actorvalues'),
  '../../sync/appearance': {},
  '../../sync/equipment': {},
  '../../sync/movementGet': { getMovement: actor => ({
    worldOrCell: actor.worldOrCell, pos: actor.pos, rot: [0, 0, 0], speed: 0, direction: 0, healthPercentage: 1,
  }) },
  '../../sync/animation': { AnimationSource: class {
    constructor(actor) { this.actor = actor; }
    getAnimation() { return this.actor.animation; }
  } },
  skyrimPlatform: {},
};
const { SendInputsService } = load('services/services/sendInputsService', stubs);
const { NetworkingService } = load('services/services/networkingService', stubs);

function rig(storage = {}) {
  const events = new EventEmitter();
  const emitter = new EventEmitter();
  const form = { idx: 37, refrId: 0xff000090, isMyClone: true };
  const world = { forms: [{ idx: 5, refrId: 123 }, form], playerCharacterFormIdx: 1,
    playerCharacterRefrId: form.refrId };
  const r = {
    form, world, emitter, storage, sent: [], incoming: [], connected: true, teleport: 19,
    values: { health: 1, stamina: 0.75, magicka: 0.8 },
    actor: {
      worldOrCell: 0x3c, pos: [1, 1, 1],
      getFormID: () => 0x14, is3DLoaded: () => true, isDead: () => false,
      getAnimationVariableBool: () => false,
      getActorValuePercentage: name => r.values[name],
      animation: { animEventName: '', numChanges: 0 },
    },
    fall: (before = 100, after = 60, maximum = 100) =>
      events.emit('fallDamage', { before, after, maximum }),
    frame: () => events.emit('update'),
    load: () => events.emit('loadGame'),
  };
  const sp = {
    storage, setTomeReadsAsked: () => true, Utility: { wait: () => new Promise(() => {}) },
    Game: { getPlayer: () => r.actor },
    Ui: { isMenuOpen: menu => r.menu === menu },
    mpClientPlugin: {
      isConnected: () => r.connected,
      send: (json, reliable) => r.sent.push({ ...JSON.parse(json), reliable }),
    },
  };
  const arrival = makeGuard(storage, sp.Game, sp.Ui, 'thornswoodCarriedOutTeleportSeq');
  arrival.getMyRemoteRefrId = () => world.playerCharacterRefrId;
  r.recovered = (seq, refrId = form.refrId) => arrival.onUpdatePropertyMessage({
    message: { propName: 'recoveredTeleport', refrId, dataDump: JSON.stringify(seq) },
  });
  const listeners = new Map([
    [RemoteServer, { getWorldModel: () => world, getCarriedOutTeleportSeq: (...args) => {
      storage.thornswoodCarriedOutTeleportSeq = r.teleport;
      return arrival.getCarriedOutTeleportSeq(...args);
    },
      getIdManager: () => ({ getId: idx => idx === 37 ? 1 : -1 }), getRiddenHorse: () => 0 }],
    [SinglePlayerService, { get isSinglePlayer() { return !!r.single; } }],
    [DeathService, { isBusy: () => !!r.busy }],
    [MagicSyncService, { isCastingHealing: () => !!r.healing }],
  ]);
  const controller = { on: events.on.bind(events), emitter, lookupListener: key => listeners.get(key) };
  emitter.on('sendMessageWithRefrId', ({message}) => {
    if ([45, 46].includes(message.t)) {
      assert.equal(Object.hasOwn(message, '_refrId'), true);
      assert.equal(message._refrId, undefined);
    }
    r.incoming.push(message.t);
  });
  r.inputs = new SendInputsService(sp, controller);
  new NetworkingService(sp, controller);
  r.reports = () => r.sent.filter(m => m.t === 45 || m.t === 46);
  r.vitals = () => r.sent.filter(m => m.t === 16 || m.t === 47);
  return r;
}

let passed = 0;
function test(label, check) {
  check();
  console.log('PASS  ' + label);
  passed++;
}

test('loss with no landing animation goes in points before ordinary values, with owner index', () => {
  const r = rig();
  r.values.health = Math.fround(80 / 150);
  r.fall(120, 80, 150);
  r.frame();
  assert.deepEqual(r.sent.slice(0, 2), [
    { t: 45, idx: 37, seq: 1, teleportSeq: 19, before: 120, maximum: 150, reliable: true },
    { t: 46, idx: 37, seq: 1, teleportSeq: 19, after: 80, reliable: true },
  ]);
  assert.deepEqual(r.vitals().map(v => v.data), [{ stamina: 0.75, magicka: 0.8 }]);
});

test('handler ignores invalid event, detached or wrong owner and loading frames', () => {
  for (const nums of [[100, 100, 100], [0, 0, 100], [60, 90, 100], [120, 60, 100],
    [50, -1, 100], [100, 1, 0], [100, NaN, 100], [NaN, 0, 100], [100, 1, Infinity]]) {
    const r = rig(); r.fall(...nums); assert.deepEqual(r.incoming, []);
  }
  for (const change of [
    r => r.connected = false, r => r.single = true, r => r.busy = true,
    r => r.actor = null, r => r.actor.getFormID = () => 0x15, r => r.actor.is3DLoaded = () => false,
    r => r.menu = 'Loading Menu',
    r => r.storage.ownerInventorySettling = true, r => r.form.isDead = true,
    r => r.world.playerCharacterFormIdx = -1, r => r.world.playerCharacterFormIdx = 0,
    r => r.form.isMyClone = false, r => r.form.refrId++, r => r.form.idx = undefined,
    r => r.form.idx = 5, r => r.form.idx = -1, r => r.teleport = 0x100000000, r => r.teleport = NaN,
  ]) {
    const r = rig(); change(r); r.fall(); assert.deepEqual(r.incoming, [], String(change));
  }
  const observed = rig();
  globalThis.__thornswoodObservationStage = 'observing';
  try { observed.fall(); } finally { delete globalThis.__thornswoodObservationStage; }
  assert.deepEqual(observed.incoming, []);
});

test('an ignored spawn landing cannot charge a new owner on a later frame', () => {
  const r = rig();
  r.storage.ownerInventorySettling = true;
  r.values.health = 0;
  r.fall(100, 0);
  r.actor.animation = { animEventName: 'JumpLand', numChanges: 1 };
  r.frame();
  delete r.storage.ownerInventorySettling;
  r.actor.animation = { animEventName: 'JumpLand', numChanges: 2 };
  r.frame();
  assert.deepEqual(r.reports(), []);
  assert.ok(r.vitals().length > 0 && r.vitals().every(m => !('health' in m.data)));
  r.values.health = 0.25;
  r.frame();
  assert.equal(r.vitals().at(-1).data.health, 0.25);
  assert.equal(r.vitals().at(-1).t, 16);
});

test('ordinary landing animation still goes and cannot fabricate a fall', () => {
  const r = rig();
  r.actor.animation = { animEventName: 'JumpLand', numChanges: 1 };
  r.values.health = 0.56;
  r.frame();
  assert.equal(r.sent.find(m => m.t === 3).data.animEventName, 'JumpLand');
  assert.deepEqual(r.reports(), []);
  assert.equal(r.vitals()[0].data.health, 0.56);
});

test('a move without a loading screen cannot attach a fall to the new order in the old cell', () => {
  for (const phase of ['same coordinates in old world', 'old coordinates', 'changing', 'loading', 'no 3D']) {
    const r = rig();
    const target = r.storage.thornswoodTeleportArrival = {
      worldOrCell: 0x1691d, pos: [1234, 0, 12], since: Date.now(), changing: phase === 'changing',
    };
    if (phase !== 'same coordinates in old world') r.actor.worldOrCell = target.worldOrCell;
    if (phase !== 'old coordinates') r.actor.pos = target.pos;
    if (phase === 'loading') r.menu = 'Loading Menu';
    if (phase === 'no 3D') r.actor.is3DLoaded = () => false;
    r.actor.animation = { animEventName: 'JumpLand', numChanges: 1 };
    r.values.health = 0;
    r.fall(100, 0);
    r.frame();
    assert.deepEqual(r.reports(), [], phase);
    assert.equal(r.storage.thornswoodFallSeq, undefined, phase);
    assert.ok(r.vitals().length && r.vitals().every(v => !('health' in v.data)), phase);
    assert.equal(r.storage.thornswoodTeleportArrival, target, phase);
    r.menu = undefined;
    r.actor.is3DLoaded = () => true;
    r.actor.worldOrCell = target.worldOrCell;
    r.actor.pos = target.pos;
    target.changing = false;
    r.actor.animation = { animEventName: 'DeathAnim', numChanges: 2 };
    r.inputs.lastSendMovementMoment.clear();
    r.frame();
    assert.equal(r.storage.thornswoodTeleportArrival, undefined, phase);
    assert.ok(r.vitals().every(v => !('health' in v.data)), phase);
    r.values.health = 0.35;
    r.fall(80, 35);
    assert.deepEqual(r.reports().map(m => [m.t, m.seq, m.teleportSeq]), [[45, 1, 19], [46, 1, 19]], phase);
  }
});

test('the destination can confirm arrival directly before the first movement packet', () => {
  const r = rig();
  r.storage.thornswoodTeleportArrival = {
    worldOrCell: r.actor.worldOrCell, pos: r.actor.pos, since: Date.now(), changing: false,
  };
  r.fall();
  assert.equal(r.storage.thornswoodTeleportArrival, undefined);
  assert.deepEqual(r.reports().map(m => [m.t, m.teleportSeq]), [[45, 19], [46, 19]]);
});

test('a second stale sample during transition cannot escape as a health change after arrival', () => {
  const r = rig();
  const target = r.storage.thornswoodTeleportArrival = {
    worldOrCell: 0x1691d, pos: [1234, 0, 12], since: Date.now(), changing: true,
  };
  r.fall();
  r.values.health = 0.6;
  r.frame();
  r.values.health = 0;
  r.actor.animation = { animEventName: 'DeathAnim', numChanges: 1 };
  r.frame();
  target.changing = false;
  r.actor.worldOrCell = target.worldOrCell;
  r.actor.pos = target.pos;
  r.inputs.lastSendMovementMoment.clear();
  r.actor.animation = { animEventName: 'JumpLand', numChanges: 2 };
  r.frame();
  assert.equal(r.storage.thornswoodTeleportArrival, undefined);
  assert.ok(r.vitals().every(v => !('health' in v.data)));
  r.values.health = 1;
  r.frame();
  assert.equal(r.vitals().at(-1).data.health, 1, 'fresh sample accepted in destination');
});

test('a delayed rejected move can request a movement correction but cannot certify an old landing', () => {
  const r = rig();
  r.storage.thornswoodTeleportArrival = {
    worldOrCell: 0x1691d, pos: [1234, 0, 12], since: Date.now() - 5000, changing: false,
  };
  r.values.health = 0.6;
  r.fall();
  assert.deepEqual(r.reports(), []);
  r.frame();
  assert.ok(r.sent.find(m => m.t === 2 && m.data.teleportSeq === 19));
  assert.ok(r.vitals().every(v => !('health' in v.data)));
});

test('a correction request before the old landing does not admit that landing', () => {
  for (const wrongCell of [true, false]) {
    const r = rig();
    const target = r.storage.thornswoodTeleportArrival = {
      worldOrCell: wrongCell ? 0x1691d : r.actor.worldOrCell,
      pos: wrongCell ? [...r.actor.pos] : [r.actor.pos[0] + 4096, 1, 1],
      since: Date.now() - 5000, changing: false,
    };
    r.frame();
    assert.ok(r.sent.some(m => m.t === 2 && m.data.teleportSeq === 19));
    assert.equal(r.storage.thornswoodTeleportArrival, target);
    r.values.health = 0;
    r.fall(100, 0);
    r.actor.animation = { animEventName: 'DeathAnim', numChanges: 1 };
    r.frame();
    assert.deepEqual(r.reports(), []);
    assert.equal(r.storage.thornswoodFallSeq, undefined);
    assert.ok(!r.vitals().some(m => m.data.health === 0));
    r.actor.worldOrCell = target.worldOrCell;
    r.actor.pos = target.pos;
    r.fall(90, 40);
    assert.deepEqual(r.reports().map(m => [m.t, m.seq, m.teleportSeq]), [[45, 1, 19], [46, 1, 19]]);
  }
});

test('a server-confirmed return from below Jorrvaskr admits later landings, not old receipts', () => {
  const r = rig();
  r.actor.worldOrCell = 0x165b5;
  r.actor.pos = [-256, -776, 64];
  const target = r.storage.thornswoodTeleportArrival = {
    worldOrCell: r.actor.worldOrCell, pos: [545.49, -48.19, -5000], since: Date.now() - 5000, changing: false,
  };
  r.frame();
  r.fall(100, 75);
  r.values.health = 0.75;
  r.frame();
  assert.equal(r.reports().length, 0);
  r.recovered(18);
  r.recovered(19, r.form.refrId + 1);
  r.recovered('19');
  assert.equal(r.storage.thornswoodTeleportArrival, target);
  r.recovered(19);
  assert.equal(r.storage.thornswoodTeleportArrival, undefined);
  r.fall(75, 25);
  assert.deepEqual(r.reports().map(m => [m.t, m.teleportSeq]), [[45, 19], [46, 19]]);
});

test('an accepted same-cell move after the timeout leaves later landings usable', () => {
  const r = rig();
  r.storage.thornswoodTeleportArrival = {
    worldOrCell: r.actor.worldOrCell, pos: [1234, 0, 12], since: Date.now() - 5000, changing: false,
  };
  r.frame();
  assert.equal(r.storage.thornswoodTeleportArrival, undefined);
  r.fall();
  assert.deepEqual(r.reports().map(m => m.t), [45, 46]);
});

test('a different injury can kill the actor between the native sample and its delivery', () => {
  const r = rig();
  r.actor.isDead = () => true;
  r.fall(75, 50);
  r.frame();
  assert.deepEqual(r.reports().map(m => m.before ?? m.after), [75, 50]);
  assert.deepEqual(r.vitals().map(m => [m.reliable, m.data.health]), [[true, 0]]);
  r.actor.animation = { animEventName: 'DeathAnim', numChanges: 1 };
  r.frame();
  assert.equal(r.vitals().filter(m => m.data.health === 0).length, 1);
});

test('a loss after a teleport is independent of the last fall before the move', () => {
  const r = rig();
  r.fall(100, 60);
  r.values.health = 0.6;
  r.frame();
  r.teleport++;
  r.values.health = 0;
  r.frame();
  const last = r.vitals().at(-1);
  assert.equal(last.t, 16);
  assert.equal(last.data.health, 0);
  assert.equal(last.reliable, true);
});

test('a different owner using the same server index is independent of the old landing', () => {
  const r = rig();
  r.fall(100, 60);
  r.world.forms[1] = { ...r.form };
  r.values.health = 0.6;
  r.frame();
  assert.equal(r.vitals()[0].data.health, 0.6);
  assert.equal(r.vitals()[0].reliable, false);
});

test('a lethal fall cannot become a second zero on landing or a resource update', () => {
  const r = rig();
  r.actor.isDead = () => true;
  r.actor.animation = { animEventName: 'JumpLandDirectional', numChanges: 1 };
  r.fall(50, 0);
  r.frame();
  r.actor.isDead = () => false;
  r.values.health = -0.1;
  r.values.stamina = 0.5;
  r.actor.animation = { animEventName: 'DeathAnim', numChanges: 2 };
  r.frame();
  assert.equal(r.reports()[1].after, 0);
  assert.ok(r.vitals().every(v => !('health' in v.data)));
  assert.equal(r.vitals().at(-1).data.stamina, 0.5);
  r.values.health = 0.1; // server correction has reached the actor
  r.frame();
  assert.equal(r.vitals().at(-1).data.health, 0.1);
  r.actor.animation = { animEventName: 'JumpLand', numChanges: 3 };
  r.values.health = 0;
  r.frame();
  assert.equal(r.vitals().at(-1).data.health, 0);
});

test('an unrelated loss or heal in the same frame follows the fall reliably, even inside the two second timer', () => {
  for (const health of [0, 0.45, 0.75]) {
    const r = rig();
    r.frame();
    r.sent.length = 0;
    r.healing = health > 0.6;
    r.values = { health, stamina: 0.4, magicka: 0.5 };
    r.fall();
    r.frame();
    assert.deepEqual(r.sent.map(m => m.t), [45, 46, health < 0.6 ? 47 : 16]);
    assert.equal(r.vitals()[0].seq, health < 0.6 ? r.reports()[0].seq : undefined);
    const follow = r.vitals()[0];
    assert.equal(follow.reliable, true);
    assert.equal(follow.data.health, health);
    if (r.healing) {
      assert.equal(follow.data.magicka, 0.5);
      assert.equal(follow.data.stamina, undefined);
      r.healing = false;
      r.values.health = 0.8;
      r.frame();
      assert.equal(r.vitals().at(-1).data.health, 0.8);
    }
    if (health === 0) {
      r.actor.animation = { animEventName: 'DeathAnim', numChanges: 1 };
      r.frame();
      assert.equal(r.vitals().filter(v => v.data.health === 0).length, 1);
    }
  }
});

test('two impacts before an update stay paired, load and reconnect do not reset sequence, wrap skips zero', () => {
  const r = rig();
  r.teleport = 0;
  r.fall(100, 90); r.fall(90, 60);
  r.load(); r.emitter.emit('connectionDisconnect'); r.emitter.emit('connectionAccepted');
  r.teleport = 21;
  r.fall(60, 50);
  assert.deepEqual(r.reports().map(v => [v.t, v.seq, v.teleportSeq]),
    [[45, 1, 0], [46, 1, 0], [45, 2, 0], [46, 2, 0], [45, 3, 21], [46, 3, 21]]);
  const reloaded = rig(r.storage);
  reloaded.fall();
  assert.equal(reloaded.reports()[0].seq, 4);
  const wrapped = rig({ thornswoodFallSeq: 0xffffffff });
  wrapped.fall();
  assert.deepEqual(wrapped.reports().map(m => m.seq), [1, 1]);
});

test('healing ending at the measured value still reports spent magicka without a health echo', () => {
  const r = rig();
  r.frame();
  r.healing = true;
  r.frame();
  r.sent.length = 0;
  r.healing = false;
  r.fall();
  r.values.health = 0.6;
  r.values.magicka = 0.7;
  r.frame();
  assert.deepEqual(r.vitals(), [{ t: 16, data: { magicka: 0.7 }, idx: 37, reliable: true }]);
});

test('the first independent health loss is immediate without bringing a regular resource update forward', () => {
  const r = rig();
  r.frame();
  r.sent.length = 0;
  r.fall();
  r.values = { health: 0.5, stamina: 0.3, magicka: 0.4 };
  r.frame();
  assert.deepEqual(r.vitals(), [{ t: 47, seq: 1, data: { health: 0.5 }, idx: 37, reliable: true }]);
  r.inputs.prevActorValuesUpdateTime -= 2001;
  r.frame();
  assert.deepEqual(r.vitals()[1].data, { stamina: 0.3, magicka: 0.4 });
  assert.equal(r.vitals()[1].reliable, false);
});

test('a forced stamina report cannot overtake the reliable health change following a fall', () => {
  const r = rig();
  r.fall(100, 45);
  r.values.health = 0.4;
  r.frame();
  r.actor.animation = { animEventName: 'JumpLand', numChanges: 1 };
  r.values.stamina = 0.3;
  r.frame();
  assert.deepEqual(r.vitals().map(m => [m.data.health, m.data.stamina, m.reliable]),
    [[0.4, 0.75, true], [undefined, 0.3, false]]);
  r.values.health = 0.35;
  r.frame();
  assert.equal(r.vitals().length, 2, 'normal health sampling cadence after the first change');
  r.actor.animation = { animEventName: 'JumpLand', numChanges: 2 };
  r.frame();
  assert.deepEqual(r.vitals().map(m => [m.data.health, m.reliable]),
    [[0.4, true], [undefined, false], [0.35, true]]);
});

test('an owner correction only restores ordinary reporting once Skyrim reflects it', () => {
  const r = rig();
  r.fall(100, 0);
  r.values.health = 0;
  r.emitter.emit('changeValuesMessage', { message: { idx: 37, data: { health: 0.01 } } });
  r.frame();
  assert.ok(!('health' in r.vitals()[0].data), 'a queued correction cannot release the stale zero');
  r.values.health = 0.01;
  r.frame();
  r.actor.animation = { animEventName: 'JumpLand', numChanges: 1 };
  r.values.health = 0;
  r.frame();
  assert.equal(r.vitals().at(-1).data.health, 0);
  assert.equal(r.vitals().at(-1).reliable, false);
});

test('no zero or NaN is echoed if Skyrim has a transient invalid sample before recovery', () => {
  const r = rig();
  r.fall(10, 0);
  r.values.health = NaN;
  r.frame();
  r.values.health = 0;
  r.actor.animation = { animEventName: 'JumpLand', numChanges: 1 };
  r.frame();
  assert.ok(r.vitals().every(m => !('health' in m.data)));
});

console.log(passed + ' passed');
