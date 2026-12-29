// node skymp5-client/test-9525-bed-exit.js
// Exercise both real samplers around the engine's UpdateAnimation relay.
// No game, socket, child process or player data.
'use strict';
const assert = require('node:assert/strict');
const { EventEmitter } = require('node:events');
const fs = require('node:fs');
const path = require('node:path');
const ts = require('typescript');

function load(file, imports) {
  const source = fs.readFileSync(path.join(__dirname, 'src', file + '.ts'), 'utf8');
  const js = ts.transpileModule(source, { compilerOptions: {
    target: ts.ScriptTarget.ES2019, module: ts.ModuleKind.CommonJS,
  } }).outputText;
  const exports = {};
  new Function('exports', 'require', js)(exports, key => imports[key] || {});
  return exports;
}

const enter = 'IdleBedLeftEnterStart';
const exit = 'IdleBedExitStart';
const wave = 'IdleWave';
const owner = 0x14;
const copy = 0xff000101;
const npc = 0xff000102;
const actors = new Map();
const handlers = [];
const scripts = [];
const sent = [];
const played = [];
const counters = new Map();
const model = { idx: 7, refrId: 0xff000001 };
const sp = {
  storage: { worldModel: { forms: [model] }, idManager: { getId: idx => idx === model.idx ? 0 : -1 } },
  Game: { getPlayer: () => actors.get(owner), getFormEx: id => actors.get(id) },
  Actor: { from: ref => ref || null }, FormType: { NPC: 43 },
  Debug: { sendAnimationEvent(ref, name) { played.push(name); } },
  hooks: { sendAnimationEvent: { add(handler, min, max, pattern) {
    if (typeof handler === 'string') {
      scripts.push(new Function('hooksStorage', handler + '\nreturn enter;')(sp.hooksStorage));
    } else handlers.push({ handler, min, max, pattern });
  } } },
  hooksStorage: {
    add(key, n) { counters.set(key, (counters.get(key) || 0) + n); },
    take(key) {
      const count = counters.get(key);
      if (!count) return false;
      if (count === 1) counters.delete(key);
      else counters.set(key, count - 1);
      return true;
    },
    get: key => counters.get(key), set: (key, value) => counters.set(key, value),
  },
  on() {}, setTomeReadsAsked: () => true,
  mpClientPlugin: { send(json, reliable) { sent.push({ ...JSON.parse(json), reliable }); } },
};
for (const id of [owner, copy, npc]) {
  actors.set(id, {
    getFormID: () => id, loaded: true, is3DLoaded() { return this.loaded; },
    isDead() { return !!this.dead; },
    getSleepState() { return this.sleep || 0; }, getSitState() { return this.sit || 0; },
    changes: [], setExpressionModifier(i, value) { this.changes.push([i, value]); },
    resetExpressionOverrides() { assert.fail('must not reset the whole face'); },
  });
}
const animation = load('sync/animation', {
  skyrimPlatform: sp, '../view/worldViewMisc': {
    getViewFromStorage: () => ({ isPersonCopy: id => id === copy || id === 0xff000305 }),
  },
});
animation.setupHooks();
const deps = {
  skyrimPlatform: sp, './clientListener': { ClientListener: class {} },
  '../../sync/animation': animation, '../sync/animation': animation,
  '../../messages': load('messages', {}),
  './modelApplyUtils': { ModelApplyUtils: {
    applyModelIsHarvested() {}, applyModelNodeScale() {}, applyModelNodeTextureSet() {},
  } },
  './playerCharacterDataHolder': { PlayerCharacterDataHolder: { getCrosshairRefId: () => 0 } },
};
const { RemoteServer } = load('services/services/remoteServer', deps);
deps['./remoteServer'] = { RemoteServer };
const { SendInputsService } = load('services/services/sendInputsService', deps);
const { NetworkingService } = load('services/services/networkingService', deps);
const { FormView } = load('view/formView', deps);
const controller = { emitter: new EventEmitter(), on() {}, lookupListener: () => ({
  getWorldModel: () => ({ forms: [model], playerCharacterFormIdx: 0 }),
}) };
new NetworkingService(sp, controller);
const sender = new SendInputsService(sp, controller);
const receiver = Object.create(RemoteServer.prototype);
const view = new FormView(model.refrId);
view.refrId = copy;
const draw = () => view.applyAll(actors.get(copy), model);
const deliver = (animEventName, numChanges) => receiver.onUpdateAnimationMessage({
  message: { idx: model.idx, data: { animEventName, numChanges } },
});
function game(name, selfId = owner, animationSucceeded = true) {
  for (const { handler, min, max, pattern } of handlers) {
    if (selfId < min || selfId > max) continue;
    if (pattern && !(pattern.endsWith('*') ? name.startsWith(pattern.slice(0, -1)) : name === pattern)) continue;
    handler.leave?.({ selfId, animEventName: name, animationSucceeded });
  }
}
function sample() {
  sender.sendAnimation();
  return sent.splice(0).map(packet => {
    assert.equal(packet.t, deps['../../messages'].MsgType.UpdateAnimation);
    assert.equal(packet.idx, model.idx);
    return [packet.data.animEventName, packet.data.numChanges, packet.reliable];
  });
}

// The trigger and the next idle can both occur before sendInputs.
assert.deepEqual(sample(), []);
game(enter);
assert.deepEqual(sample(), [[enter, 1, true]], 'a dropped enter must not race a reliable wake');
game(exit);
game(wave);
assert.deepEqual(sample(), [[exit, 2, true], [wave, 3, false]], 'the next idle cannot erase wake');
assert.deepEqual(sample(), [], 'the same sample is never sent twice');
game(enter, owner, false);
game(exit, copy);
assert.deepEqual(sample(), [], 'a failed or remote animation is not an owner action');
game('IdleChairLeftExit');
game('IdleBedsideWave');
assert.deepEqual(sample(), [['IdleBedsideWave', 5, false]], 'ordinary events still coalesce');

// The observer can get both packets before a draw. It may not even have
// loaded this actor's 3D yet. Use only the fields older servers provided.
deliver(enter, 1);
draw();
assert.deepEqual(played.splice(0), [enter]);
actors.get(copy).loaded = false;
deliver(exit, 2);
deliver(wave, 3);
assert.equal(draw(), true);
assert.deepEqual(played, []);
actors.get(copy).loaded = true;
draw();
draw();
assert.deepEqual(played.splice(0), [exit, wave], 'wake survives until 3D is ready and plays once');
deliver(exit, 2);
deliver(enter, 1);
draw();
assert.deepEqual(played, [], 'a duplicate or overtaken bed event cannot put them back to sleep');
deliver('IdleBedRightEnterStart', 4);
draw();
deliver(exit, 5);
draw();
draw();
assert.deepEqual(played.splice(0), ['IdleBedRightEnterStart', exit], 'a second visit has its own wake');
assert.equal(counters.get('skymp.idleAllowed.' + copy + ':' + exit), 2, 'one graph allowance per wake');
// Unreliable idles are not ordered with reliable bed changes. Exercise
// both cases, with the newer idle already drawn or still pending.
deliver(wave, 7);
deliver(exit, 6);
draw();
assert.deepEqual(played.splice(0), [exit, wave]);
deliver(wave, 9);
draw();
deliver(exit, 8);
draw();
draw();
assert.deepEqual(played.splice(0), [wave, exit], 'a late wake cannot replay an idle');
console.log('PASS bed transitions survive sampling, delivery and deferred rendering');

// #9514. Handler notifications arrive after the graph accepted or refused
// an event. A packet or a queued Debug call alone cannot release a blink.
const me = actors.get(owner);
const peer = actors.get(copy);
const open = [[0, 0], [1, 0]];
assert.deepEqual(me.changes.splice(0), open, 'the owner’s one wake releases both eyelids');
assert.deepEqual(peer.changes.splice(0), open, 'only the copy whose exit played is changed');
game(exit, owner, false);
game('IdleChairLeftExit');
game('IdleBedLeftEnterStart');
game(exit, copy, false);
game('IdleWave', copy);
game(exit, 0xff000305); // The copy disappeared before the handler ran.
game(exit, npc);
assert.deepEqual(actors.get(npc).changes, [], 'a dynamically created NPC is not another person');
peer.loaded = false;
game(exit, copy);
peer.loaded = true;
peer.sleep = 3;
game(exit, copy);
peer.sleep = 0;
peer.sit = 2;
game(exit, copy);
peer.sit = 0;
me.dead = true;
game(exit);
me.dead = false;
assert.deepEqual(me.changes, []);
assert.deepEqual(peer.changes, []);
animation.setupHooks(); // Another auth attempt does not install another wake handler.
me.sleep = 4;
game(exit);
assert.deepEqual(me.changes, open);
assert.deepEqual(peer.changes, [], 'one person waking never changes anyone else');
console.log('PASS only the waking actor releases the two blink channels');

// On a repeated auth attempt the same module has run setupHooks twice.
// As in HookCore::Enter, each registered script sees the previous result.
counters.clear();
deliver(exit, 10);
draw();
function graphEvent(name) {
  const ctx = { selfId: copy, animEventName: name };
  for (const script of scripts) script(ctx);
  return ctx.animEventName;
}
assert.equal(graphEvent(played.shift()), exit, 'another auth attempt cannot consume a single wake twice');
assert.equal(graphEvent(exit), '', 'a local unsent wake is still blocked');
console.log('PASS repeated authentication preserves exactly one graph allowance');
