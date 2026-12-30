'use strict';
// Thornswood #9498. A change of world discards the observer's views but
// retains the movement and pose in the model. Exercise that path through
// the real receivers and renderer, recording the calls made to Skyrim.
const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const ts = require('typescript');

function load(file, imports) {
  const source = fs.readFileSync(path.join(__dirname, 'src', file + '.ts'), 'utf8');
  const js = ts.transpileModule(source, { compilerOptions: {
    target: ts.ScriptTarget.ES2020, module: ts.ModuleKind.CommonJS,
  } }).outputText;
  const exports = {};
  new Function('exports', 'require', js)(exports, key => imports[key] || {});
  return exports;
}

const calls = [];
let cell = 1;
const sp = {
  storage: { idManager: { getId: idx => idx === 7 ? 0 : -1 } },
  Game: { getPlayer: () => ({ getWorldSpace: () => ({ getFormID: () => cell }) }) },
  Actor: { from: ref => ref }, FormType: { NPC: 43 }, Menu: {},
  Debug: { sendAnimationEvent: (_, name) => calls.push(name) },
  setCollision: (_, enabled) => calls.push('collision ' + enabled),
  hooksStorage: { get() {}, set() {}, add() {} }, on() {}, once() {},
};
const listener = { ClientListener: class {} };
const anim = load('sync/animation', { skyrimPlatform: sp });
const mounts = { currentMountForView: () => false, retireView() {} };
const deps = {
  skyrimPlatform: sp, './clientListener': listener, '../services/services/clientListener': listener,
  '../../sync/animation': anim, '../sync/animation': anim,
  '../sync/movementApply': { applyMovement: (_, move) => calls.push(move.runMode) },
  '../services/spApiInteractor': { SpApiInteractor: { getControllerInstance: () => ({ lookupListener: () => mounts }) } },
  './modelApplyUtils': { ModelApplyUtils: {
    applyModelIsHarvested() {}, applyModelNodeScale() {}, applyModelNodeTextureSet() {},
  } },
  './playerCharacterDataHolder': { PlayerCharacterDataHolder: { getCrosshairRefId: () => 0 } },
  './ownNameTag': { OwnNameTag: class {} }, '../logging': { logTrace() {} },
};
const { RemoteServer } = load('services/services/remoteServer', deps);
deps['./formView'] = load('view/formView', deps);
deps['./formViewArray'] = load('view/formViewArray', deps);
const { WorldView } = load('view/worldView', deps);

function observer(fields = {}) {
  const model = { idx: 7, refrId: 0xff000012, appearance: {}, isHostedByOther: true, ...fields };
  sp.storage.worldModel = { forms: [model] };
  const receiver = Object.create(RemoteServer.prototype);
  const world = new WorldView(sp, { on() {}, once() {} });
  const views = world.getFormViews();
  let serial = 0, localId = 0xff000100, pending;
  function arrive() {
    const old = views.getNthFormView(0);
    cell++;
    world.resetAllFormViewsIfPlayerChangedWorld();
    assert.equal(views.getNthFormView(0), undefined);
    views.updateForm(model, 0);
    const view = views.getNthFormView(0);
    assert.notEqual(view, old);
    view.refrId = ++localId;
    view.drawOverHead = () => {};
  }
  arrive();
  return {
    arrive,
    move(runMode, moveSeq = ++serial) {
      receiver.onUpdateMovementMessage({ message: { idx: 7, data: { runMode, moveSeq, worldOrCell: cell } } });
    },
    pose(animEventName) {
      receiver.onUpdateAnimationMessage({ message: { idx: 7, data: { animEventName, numChanges: ++serial } } });
    },
    get pending() { return pending; },
    draw(loaded = true) {
      pending = views.getNthFormView(0).applyAll({ getFormID: () => localId, is3DLoaded: () => loaded }, model);
      return calls.splice(0);
    },
  };
}

const chair = 'IdleChairFrontEnter';
const seated = ['IdleChairEnterInstant', 'collision false'];
for (const mode of ['Running', 'Walking', 'Sprinting']) {
  const peer = observer();
  peer.move('Standing');
  assert.deepEqual(peer.draw(), ['Standing']);
  peer.pose(chair);
  assert.deepEqual(peer.draw(), [chair, 'collision false']);
  peer.arrive();
  peer.move(mode);
  assert.deepEqual(peer.draw(), [mode], mode + ' must not be followed by the old chair pose');
  peer.move(mode);
  assert.deepEqual(peer.draw(), [mode]);
  assert.deepEqual(peer.draw(), []);
  peer.move('Standing');
  assert.deepEqual(peer.draw(), ['Standing']);
}
for (const pose of ['MotionDrivenIdle', 'IdleDialogueExpressiveStart', 'IdleJarlChairEnterInstant',
  'IdleStoolEnter', 'IdleSnowElfPrinceFireAndForget', 'ChairReadingStart', 'IdleTableMugEnter']) {
  const peer = observer();
  peer.pose(pose);
  peer.arrive();
  peer.move('Walking');
  assert.deepEqual(peer.draw(), ['Walking'], pose + ' cannot be restored after walking away');
}

// The enter can also arrive while the new copy has no 3D. A newer step
// supersedes it before the first draw, even if the person has since stopped.
{
  const peer = observer();
  peer.pose('IdleChairWrite');
  assert.deepEqual(peer.draw(false), []);
  peer.move('Walking');
  assert.deepEqual(peer.draw(false), ['Walking']);
  peer.move('Standing');
  assert.deepEqual(peer.draw(), ['Standing']);
}
{
  const peer = observer();
  peer.pose(chair);
  peer.arrive();
  peer.move('Standing');
  peer.move('Running', 1); // older than the standing update
  assert.deepEqual(peer.draw(), ['Standing', ...seated], 'still seated');
  peer.pose('IdleChairFrontExit');
  peer.move('Running');
  assert.deepEqual(peer.draw(), ['Running', 'IdleChairFrontExit', 'collision true']);
  peer.arrive();
  peer.move('Running');
  peer.pose('IdleWave');
  assert.deepEqual(peer.draw(), ['Running', 'IdleWave'], 'newer animation survives a reset');
  peer.pose('IdleBedExitStart');
  peer.move('Walking');
  assert.deepEqual(peer.draw(), ['Walking', 'IdleBedExitStart'], 'a wake cannot be lost');
}
{
  const peer = observer();
  peer.pose('IdleWave');
  peer.move('Walking');
  assert.deepEqual(peer.draw(), ['Walking', 'IdleWave'], 'walking does not discard unrelated gestures');
  peer.pose(chair);
  assert.deepEqual(peer.draw(), [chair, 'collision false'], 'a seat taken after a move belongs to this arrival');
  peer.pose('IdleBedLeftEnterStart');
  peer.move('Standing');
  assert.deepEqual(peer.draw(), ['Standing', 'IdleBedLeftEnterStart'], 'a bed transition survives');
}
// An accepted wake is still waiting for a view when an old chair pose
// is superseded. The first walk can arrive before the 3D model does.
{
  const peer = observer();
  peer.pose('IdleBedExitStart');
  peer.pose(chair);
  peer.move('Running');
  assert.deepEqual(peer.draw(false), ['Running']);
  assert.equal(peer.pending, true, 'wake remains scheduled while the 3D model loads');
  assert.deepEqual(peer.draw(), ['IdleBedExitStart']);
  assert.equal(peer.pending, false, 'no further work after the wake');
  assert.deepEqual(peer.draw(), []);
}
for (const fields of [{ appearance: undefined }, { isMyClone: true }, { thornswoodMount: 12 }]) {
  const other = observer(fields);
  other.pose(chair);
  other.move('Walking');
  assert.deepEqual(other.draw(), ['Walking', ...seated], 'only other people moving on foot');
}
console.log('PASS  Remote movement retires an old seat across observer world changes');
