'use strict';
// Apply a live transform to two already-spawned client views of one board.
const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const ts = require('../../../skymp5-client/node_modules/typescript');
const root = path.resolve(__dirname, '../../../skymp5-client/src');
function method(file, name, env) {
  const source = fs.readFileSync(path.join(root, file), 'utf8');
  const parsed = ts.createSourceFile(file, source, ts.ScriptTarget.Latest, true);
  const cls = parsed.statements.find(ts.isClassDeclaration);
  const member = cls.members.find((m) => m.name?.getText(parsed) === name);
  assert(member, name);
  const js = ts.transpileModule(`class Subject { ${member.getText(parsed)} }`, {
    compilerOptions: { target: ts.ScriptTarget.ES2020 },
  }).outputText;
  return new Function(...Object.keys(env), js + `\nreturn Subject.prototype.${name};`)(...Object.values(env));
}

const setRobes = method('services/services/remoteServer.ts', 'setSpellcastingRobes', {});
const fullPlugins = ['Skyrim.esm', 'Extra.esp', 'FullRobes.esp'];
const lightPlugins = ['Extra.esl', 'LightRobes.esp'];
const robeCalls = [];
const robeClient = { sp: {
  Game: {
    getModCount: () => fullPlugins.length,
    getModName: (index) => fullPlugins[index],
    getLightModCount: () => lightPlugins.length,
    getLightModName: (index) => lightPlugins[index],
  },
  setSpellcastingRobes: (ids) => robeCalls.push(ids),
} };
setRobes.call(robeClient, [
  [0x10cff1, 'Skyrim.esm'], [0x1b8f0, 'fullrobes.esp'],
  [0x831, 'LIGHTROBES.ESP'], [0xfff, 'Missing.esl'], [0x1000, 'LightRobes.esp'],
  [0x1000000, 'FullRobes.esp'], ['123', 'Skyrim.esm'], null,
]);
setRobes.call(robeClient, []);
setRobes.call(robeClient);
setRobes.call({ sp: {} }, [[0x10cff1, 'Skyrim.esm']]);
assert.deepEqual(robeCalls, [[0x10cff1, 0x0201b8f0, 0xfe001831], [], undefined]);
console.log('PASS: robe forms follow the client slots and the rule clears at disconnect');

const receive = method('services/services/remoteServer.ts', 'onUpdatePropertyMessage', {});
const moves = [];
const apply = method('view/formView.ts', 'applyAll', {
  FormView: {}, Actor: { from: () => null }, storage: {},
  PlayerCharacterDataHolder: { getCrosshairRefId: () => 0 },
  ModelApplyUtils: {}, setDefaultAnimsDisabled() {}, applyMovement() {},
  Game: { getFormEx: (id) => id }, Cell: { from: () => null }, WorldSpace: { from: (id) => id },
  TESModPlatform: { moveRefrToPosition: (...args) => moves.push(args) },
});

// The real check applyAll makes on every body (#9919), with the fields a new
// view starts with: a body the server says is whole is left as it is.
const wholeBody = { criticalStage: 0, criticalStageOn: 0,
  applyCriticalStage: method('view/formView.ts', 'applyCriticalStage', {
    Actor: { from() { throw new Error('a whole body is not touched'); } },
  }) };

// Reuse the real view and receipt path for an already-drawn server NPC.
const npc = { isDead: () => false, is3DLoaded: () => false,
  getBaseActorValue: (name) => npc[name] ?? 0.7,
  setActorValue(name, value) { this[name] = value; } };
const npcApply = method('view/formView.ts', 'applyAll', {
  FormView: {}, Actor: { from: (ref) => ref }, storage: {},
  PlayerCharacterDataHolder: { getCrosshairRefId: () => 0 },
  ModelApplyUtils: {}, setDefaultAnimsDisabled() {},
  applyMovement(_ref, movement, _isClone, applyHealth) {
    if (applyHealth !== false) { npc.health = movement.healthPercentage; }
  },
  setActorValuePercentage(ref, _key, value) { ref.health = value; },
});
const pending = [];
const changeValues = method('services/services/remoteServer.ts', 'onChangeValuesMessage', {
  once(_name, fn) { pending.push(fn); },
  Actor: { from: (ref) => ref }, getObjectReference: () => npc,
  setActorValuePercentage(ref, _key, value) { ref.health = value; },
});
const npcForm = { refrId: 0x100000100, serverNpcHealth: true, healthPercentage: 0.8,
  movement: { healthPercentage: 0.8 }, isHostedByOther: true, numMovementChanges: 1 };
const npcView = { ...wholeBody, removeNickname() {}, drawOverHead() {}, isHostedHere: () => false,
  movState: {}, isSetNodeScaleApplied: true, isSetNodeTextureSetApplied: true };
const receiver = { worldModel: { forms: [npcForm] }, getIdManager: () => ({ getId: () => 0 }),
  getMyActorIndex: () => 1, changed() {}, skipFormViewCreation: () => true,
  extractUpdatePropertyMessageData: (msg) => JSON.parse(msg.dataDump) };
function drawNpc() {
  npcView.lastHarvestedApply = npcView.lastOpenApply = Date.now();
  npcApply.call(npcView, npc, npcForm);
}
drawNpc();
assert.equal(npc.health, 0.8, 'a damaged NPC streams with the server health');
assert.equal(npc.healRate, 0, 'a server-owned view has no independent health recovery');
changeValues.call(receiver, { message: { idx: 12, data: { health: 0.5 } } });
pending.splice(0).forEach((fn) => fn());
drawNpc();
npcForm.numMovementChanges++;
drawNpc();
assert.equal(npc.health, 0.5, 'an earlier movement snapshot cannot heal the NPC');
changeValues.call(receiver, { message: { idx: 12, data: { health: 0.6 } } });
pending.splice(0).forEach((fn) => fn());
drawNpc();
assert.equal(npc.health, 0.6, 'server-issued recovery continues to reach the view');
receive.call(receiver, { message: {idx: 12, refrId: 0x101,
  propName: 'serverNpcHealth', dataDump: 'false'} });
assert.equal(npcForm.serverNpcHealth, true, 'old reference updates cannot retarget a reused slot');
receive.call(receiver, { message: {idx: 12, refrId: 0x100,
  propName: 'serverNpcHealth', dataDump: 'false'} });
drawNpc();
assert.equal(npc.healRate, 0.7, 'client hosting restores the character’s original recovery');
console.log('PASS: NPC health follows the reliable update and ignores movement replays');
// The real hosting check applyAll asks (#6254), over the same empty storage.
const isHostedHere = method('view/formView.ts', 'isHostedHere', { storage: {}, localIdToRemoteId: (id) => id });
const idx = 12;
const board = 0xff000100;
const clients = [0xff005000, 0xff006000].map((id) => {
  const form = { idx, refrId: board, movement: { pos: [0, 0, 0], rot: [0, 0, 0], worldOrCell: 60 } };
  return {
    form, ref: { id, is3DLoaded: () => false },
    view: { ...wholeBody, removeNickname() {}, drawOverHead() {}, isHostedHere, movState: {}, isSetNodeScaleApplied: true, isSetNodeTextureSetApplied: true },
    server: { worldModel: { forms: [form] }, getIdManager: () => ({ getId: () => 0 }),
      // RemoteServer.changed, as written (#6254): one more change on the form.
      changed(f) { f.numChanges = (f.numChanges || 0) + 1; },
      skipFormViewCreation: () => false, extractUpdatePropertyMessageData: (m) => JSON.parse(m.dataDump) },
  };
});
for (const transform of [
  { pos: [0, 0, 0], rot: [0, 0, 90], worldOrCell: 60 },
  { pos: [11, 22, 33], rot: [0, 0, 90], worldOrCell: 60 },
]) {
  moves.length = 0;
  for (const { form, ref, view, server } of clients) {
    receive.call(server, { message: { idx, refrId: board, propName: 'placedTransform', dataDump: JSON.stringify(transform) } });
    view.lastHarvestedApply = view.lastOpenApply = Date.now();
    apply.call(view, ref, form);
    apply.call(view, ref, form);
  }
  assert.deepEqual(moves, clients.map(({ ref }) => [ref, null, 60, ...transform.pos, 0, 0, Math.PI / 2]));
  assert.deepEqual(clients.map(({ form }) => form.movement.pos), [transform.pos, transform.pos]);
}
console.log('PASS: both existing client views move and rotate once per update and retain the latest spawn transform');

// The mount relation is an owner-authorized server lease. A mocked native
// relation provides the same GetMount result that the real client queries;
// this checks the actual RemoteServer method without running Skyrim.
{
  let now=1000;
  const own=0xff000100, other=0xff000200, horse=0x100000789;
  const locals=new Map([[other,0xff000020],[horse,0xff000030]]);
  const relations=new Map(), activates=[], dismounts=[], packets=[];
  const actors=new Map();
  for (const id of [0x14,0xff000020,0xff000030,0xff000021]) actors.set(id, {
    id,is3DLoaded:()=>true,
    activate(rider){activates.push([id,rider.id]);relations.set(rider.id,id);},
    dismount(){dismounts.push(id);relations.delete(id);}
  });
  const reconcile=method('services/services/remoteServer.ts','reconcileMounts',{
    Date:{now:()=>now}, Actor:{from:x=>x},Game:{getFormEx:id=>actors.get(id)},
    remoteIdToLocalId:id=>locals.get(id)||0,messages:{MsgType:{CustomPacket:1}}
  });
  const context={sp:{getCurrentMount:id=>relations.get(id)||0},lastMountHeartbeat:0,
    mountAttempts:new Map(),mountedLocals:new Map(),getMyRemoteRefrId:()=>own,
    controller:{emitter:{emit(_n,e){packets.push(JSON.parse(e.message.contentJsonDump));}}},
    worldModel:{forms:[{refrId:own},{refrId:other},{refrId:horse}]}};
  const step=()=>{now+=500;reconcile.call(context);};
  const [owner,observed]=context.worldModel.forms;
  relations.set(0x14,0xff000030);step();
  assert.deepEqual(dismounts,[0x14],'native ride without an authorized lease is removed');
  owner.thornswoodMount=horse;step();step();
  assert.deepEqual(activates,[[0xff000030,0x14]],'authorized owner attaches once');
  assert.equal(packets.at(-1).horseId,0x789,'heartbeat uses the server horse ID');
  relations.delete(0x14);step();
  assert.equal(packets.at(-1).horseId,0,'owner dismount reports no horse');
  assert.equal(activates.length,1,'dismount never retries the owner mount');
  owner.thornswoodMount=null;step();
  observed.thornswoodMount=horse;step();step();
  assert.deepEqual(activates.at(-1),[0xff000030,0xff000020],'observer attaches to the streamed horse');
  assert.equal(activates.length,2);
  locals.set(other,0xff000021);step();step();
  assert.deepEqual(activates.at(-1),[0xff000030,0xff000021],'observer reattaches a newly streamed clone');
  assert.equal(activates.length,3);
  observed.thornswoodMount=null;step();
  assert.equal(dismounts.at(-1),0xff000021,'lease release dismounts the current observer clone');
  const n=activates.length;step();assert.equal(activates.length,n,'released lease cannot remount');
  console.log('PASS: mounted owner, actual horse heartbeat, dismount, observer stream and lease release');
}
