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

// The names onUpdatePropertyMessage puts on a placed reference itself, as written.
const placedReferenceProps = new Function(fs.readFileSync(path.join(root, 'services/services/remoteServer.ts'), 'utf8')
  .match(/const placedReferenceProps = [\s\S]*?\]\);/)[0] + ' return placedReferenceProps;')();
const receive = method('services/services/remoteServer.ts', 'onUpdatePropertyMessage', { placedReferenceProps });
// Thornswood #10547: a faction takes our character in while it stands here.
const told = [];
const ownForm = { refrId: 0xff000001 }, otherForm = { refrId: 0xff000002 };
const member = { worldModel: { forms: [ownForm, otherForm], playerCharacterFormIdx: 0 },
  getIdManager: () => ({ getId: (idx) => idx }), changed() {}, skipFormViewCreation: () => false,
  extractUpdatePropertyMessageData: (msg) => JSON.parse(msg.dataDump),
  setSpellcastingRobes: (forms) => told.push(forms) };
const forswornFurs = [[0xd8d50, 'Skyrim.esm']];
receive.call(member, { message: { idx: 0, refrId: 0xff000001,
  propName: 'spellcastingRobes', dataDump: JSON.stringify(forswornFurs) } });
receive.call(member, { message: { idx: 1, refrId: 0xff000002,
  propName: 'spellcastingRobes', dataDump: '[]' } });
receive.call(member, { message: { idx: 0, refrId: 0xff000001,
  propName: 'isDead', dataDump: 'false' } });
assert.deepEqual(told, [forswornFurs]);
console.log('PASS: our own game learns what it may cast in as a faction takes us in');
const moves = [];
const FormType = { Door: 29, NPC: 43 };
const apply = method('view/formView.ts', 'applyAll', {
  FormType, FormView: {}, Actor: { from: () => null }, storage: {},
  PlayerCharacterDataHolder: { getCrosshairRefId: () => 0 },
  ModelApplyUtils: {}, setDefaultAnimsDisabled() {}, applyMovement() {},
  Game: { getFormEx: (id) => id }, Cell: { from: () => null }, WorldSpace: { from: (id) => id },
  TESModPlatform: { moveRefrToPosition: (...args) => moves.push(args) },
});

// The real check applyAll makes on every body (#9919), with the fields a new
// view starts with: a body the server says is whole is left as it is.
const wholeBody = { criticalStage: 0, criticalStageOn: 0,
  applyFrozen() {}, applyInvisible() {}, applyCastsQuietly() {}, applyCriticalStage: method('view/formView.ts', 'applyCriticalStage', {
    Actor: { from() { throw new Error('a whole body is not touched'); } },
  }) };

// Reuse the real view and receipt path for an already-drawn server NPC.
const npc = { isDead: () => false, is3DLoaded: () => false,
  getBaseActorValue: (name) => npc[name] ?? 0.7,
  setActorValue(name, value) { this[name] = value; } };
const npcApply = method('view/formView.ts', 'applyAll', {
  FormType, FormView: {}, Actor: { from: (ref) => ref }, storage: {},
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
  for (const id of [0x14,0xff000020,0xff000030,0xff000031,0xff000021]) actors.set(id, {
    id,is3DLoaded:()=>true,
    activate(rider){activates.push([id,rider.id]);relations.set(rider.id,id);},
    dismount(){dismounts.push(id);relations.delete(id);}
  });
  let clockOffset=0;
  const reconcile=method('services/services/remoteServer.ts','reconcileMounts',{
    WorldCleanerService: class {},
    globalThis:{performance:{now:()=>now}}, Date:{now:()=>now+clockOffset}, Actor:{from:x=>x},Game:{getFormEx:id=>actors.get(id)},
    remoteIdToLocalId:id=>locals.get(id)||0,messages:{MsgType:{CustomPacket:1}}
  });
  const storms=[];
  let connected=true;
  const context={sp:{getCurrentMount:id=>relations.get(id)||0, mpClientPlugin:{isConnected:()=>connected},
    setMountedStorm:(id,penalty)=>storms.push([id,penalty])},lastMountHeartbeat:0,
    mountAttempts:new Map(),mountedLocals:new Map(),teleportsOnTheirWay:new Map(),getMyRemoteRefrId:()=>own,
    getIdManager:member.getIdManager,changed:member.changed,skipFormViewCreation:member.skipFormViewCreation,
    extractUpdatePropertyMessageData:member.extractUpdatePropertyMessageData,
    controller:{lookupListener:()=>({mountBusy:(id,detach)=>{
      if (detach && relations.has(id)) actors.get(id).dismount();
    }}),emitter:{emit(_n,e){packets.push(JSON.parse(e.message.contentJsonDump));}}},
    worldModel:{forms:[{refrId:own},{refrId:other},{refrId:horse}],playerCharacterFormIdx:0}};
  const step=()=>{now+=500;reconcile.call(context);};
  const [owner,observed]=context.worldModel.forms;
  owner.thornswoodNeeds={mountStorm:15};
  relations.set(0x14,0xff000030);step();
  assert.deepEqual(dismounts,[0x14],'native ride without an authorized lease is removed');
  context.teleportsOnTheirWay.set(0x14,{form:undefined});
  owner.thornswoodMount=horse;step();
  assert(!activates.length,'a stale lease cannot seat the player during a gate transfer');
  context.teleportsOnTheirWay.clear();step();
  assert(!activates.length,'the old lease cannot seat the rider while MoveTo loads the next scene');
  // The same horse may be authorized again after the server lets it go.
  for (const value of [null,horse]) receive.call(context,{
    message:{idx:0,refrId:own,propName:'thornswoodMount',dataDump:JSON.stringify(value)}});
  step();
  assert(!storms.some(([id])=>id),'a lease and an activation alone do not slow the horse');
  step();
  assert.deepEqual(activates,[[0xff000030,0x14]],'authorized owner attaches once');
  assert.equal(packets.at(-1).horseId,0x789,'heartbeat uses the server horse ID');
  assert.deepEqual(storms.at(-1),[0xff000030,15],'the penalty uses the actual local horse');
  receive.call({...member,worldModel:context.worldModel}, {message:{
    idx:0,refrId:own,propName:'thornswoodNeeds',dataDump:'{"mountStorm":12}' }});
  step();
  assert.deepEqual(storms.at(-1),[0xff000030,12],'the server can tune the penalty during a ride');
  connected=false;step();
  assert.deepEqual(storms.at(-1),[0,0],'a stale model cannot reapply weather after the client closes');
  connected=true;step();
  const sent=storms.length;
  reconcile.call(context);
  assert.equal(storms.length,sent,'no native work between mount heartbeats');
  step();
  assert.deepEqual(storms.slice(sent),[[0xff000030,12]],'retry the desired state once on the next heartbeat');
  for(const penalty of [0,-1,100,Infinity,NaN,'15',undefined]){
    owner.thornswoodNeeds={mountStorm:penalty};step();
    assert.deepEqual(storms.at(-1),[0,0],'invalid or expired weather clears the slowdown');
  }
  owner.thornswoodNeeds={mountStorm:15};step();
  assert.deepEqual(storms.at(-1),[0xff000030,15]);
  clockOffset=-60000;
  relations.delete(0x14);step();
  assert.deepEqual(storms.at(-1),[0,0],'dismount clears the storm even after a clock change');
  assert.equal(packets.at(-1).horseId,0,'owner dismount reports no horse');
  assert.equal(activates.length,1,'dismount never retries the owner mount');
  owner.thornswoodMount=null;step();
  storms.length=0;
  observed.thornswoodNeeds={mountStorm:15};
  observed.thornswoodMount=horse;step();step();
  assert.deepEqual(activates.at(-1),[0xff000030,0xff000020],'observer attaches to the streamed horse');
  assert.equal(activates.length,2);
  locals.set(other,0xff000021);step();step();
  assert.deepEqual(activates.at(-1),[0xff000030,0xff000021],'observer reattaches a newly streamed clone');
  assert.equal(activates.length,3);
  observed.thornswoodMount=null;step();
  assert.equal(dismounts.at(-1),0xff000021,'lease release dismounts the current observer clone');
  const n=activates.length;step();assert.equal(activates.length,n,'released lease cannot remount');
  assert(!storms.some(([id])=>id),'another rider cannot slow a horse in our game');
  console.log('PASS: mounted owner, actual horse heartbeat, dismount, observer stream and lease release');

  // The same remote horse can come back with a different local reference.
  owner.thornswoodMount=horse;relations.set(0x14,0xff000030);step();
  assert.deepEqual(storms.at(-1),[0xff000030,15]);
  locals.delete(horse);step();
  assert.deepEqual(storms.at(-1),[0,0],'an unresolved horse clears the old target');
  locals.set(horse,0xff000031);step();
  assert.deepEqual(storms.at(-1),[0,0],'the old horse no longer matches the lease');
  relations.set(0x14,0xff000031);step();
  assert.deepEqual(storms.at(-1),[0xff000031,15],'a matching replacement receives the current penalty');
  actors.get(0x14).is3DLoaded=()=>false;step();
  assert.deepEqual(storms.at(-1),[0,0],'an unloaded rider cannot hold the slowdown');
  actors.get(0x14).is3DLoaded=()=>true;step();
  assert.deepEqual(storms.at(-1),[0xff000031,15]);
  owner.thornswoodMount=null;step();
  assert.deepEqual(storms.at(-1),[0,0],'revoking an active lease clears the slowdown');
  owner.thornswoodMount=horse;relations.set(0x14,0xff000031);step();
  assert.deepEqual(storms.at(-1),[0xff000031,15]);
  const storage={ownerModelSet:true, ownerModel:{thornswoodCharacter:{unlocks:{locks:2, ride:1}}}};
  const disconnect=method('services/services/remoteServer.ts','handleConnectionAccepted',
    {storage,carriedOutTeleportSeqKey:'seq',logTrace(){}});
  disconnect.call({...context,teleportsOnTheirWay:new Map(),setSpellcastingRobes(){},
    releaseOwnerInventory:method('services/services/remoteServer.ts','releaseOwnerInventory',{storage}),
    cancelOwnerSpawn:method('services/services/remoteServer.ts','cancelOwnerSpawn',{storage})});
  assert.deepEqual(storms.at(-1),[0,0],'disconnect clears the horse without another update');
  assert.equal(storage.ownerModelSet, false, 'disconnect unpublishes the old owner before another update');
  assert.equal(storage.ownerModel, undefined, 'disconnect drops all the old owner’s paid skills');
  console.log('PASS: mounted storms follow owner weather, streamed references and disconnect');
}

// Thornswood #10234. Riding a horse the plugins placed: the client's own
// receipt, view and sending code around a stand-in game and server. The
// rider sits 60 units above the horse's place, and the ground is at 0.
{
  let now = 1000;
  const own = 0xff000100, localHorse = 0x68d74, horseId = 0x100000000 + localHorse, saddle = 60;
  const FakeDate = { now: () => now };
  const storage = {};
  const horse = { z: 0, x: 0, id: localHorse, cleared: 0, getFormID: () => localHorse, is3DLoaded: () => true,
    clearKeepOffsetFromActor() { this.cleared++; } };
  const player = { getFormID: () => 0x14 };
  let applied = 0, animsOff;
  const forms = [{ idx: 1, refrId: own, movement: {} }, { idx: 2, refrId: horseId, serverNpcHealth: true,
    isHostedByOther: true, numMovementChanges: 0, movement: { pos: [0, 0, 0], rot: [0, 0, 0], worldOrCell: 60 } }];
  const RemoteServer = {}, FormView = { moveEveryMs: 2000 };
  const remote = { worldModel: { forms, playerCharacterFormIdx: 0 },
    getIdManager: () => ({ getId: (idx) => idx - 1 }), getMyRemoteRefrId: () => own,
    currentMountForView: () => localHorse, getCarriedOutTeleportSeq: () => 0,
    getRiddenHorse() { return forms[0].thornswoodMount || 0; },
    changed(f) { f.numChanges = (f.numChanges || 0) + 1; },
    skipFormViewCreation: method('services/services/remoteServer.ts', 'skipFormViewCreation', {}),
    extractUpdatePropertyMessageData: (m) => JSON.parse(m.dataDump) };
  const tell = (idx, refrId, propName, value) => receive.call(remote,
    { message: { idx, refrId, propName, dataDump: JSON.stringify(value) } });

  const view = { ...wholeBody, animState: {}, refrId: localHorse, lastHarvestedApply: Infinity, lastOpenApply: Infinity, removeNickname() {}, drawOverHead() {}, noteMoved() {},
    isHostedHere: method('view/formView.ts', 'isHostedHere', { storage, localIdToRemoteId: (id) => id }),
    movState: {}, isSetNodeScaleApplied: true, isSetNodeTextureSetApplied: true };
  const draw = method('view/formView.ts', 'applyAll', { Date: FakeDate, FormView, RemoteServer, storage,
    SpApiInteractor: { getControllerInstance: () => ({ lookupListener: () => remote }) },
    Actor: { from: (ref) => ref === horse ? { ...horse, isDead: () => false, getBaseActorValue: () => 1, setActorValue() {},
      clearKeepOffsetFromActor: () => horse.cleared++ } : null },
    PlayerCharacterDataHolder: { getCrosshairRefId: () => 0 }, ModelApplyUtils: {}, FormType,
    setDefaultAnimsDisabled: (_id, off) => { animsOff = off; }, setActorValuePercentage() {},
    applyMovement(ref, m) { applied++; [ref.x, , ref.z] = m.pos; } });

  const sent = [];
  const movementKeySource = fs.readFileSync(path.join(root, 'services/services/sendInputsService.ts'), 'utf8')
    .match(/const movementKey = [\s\S]*?\n};/)[0];
  const movementKey = new Function(ts.transpileModule(movementKeySource, {
    compilerOptions: { target: ts.ScriptTarget.ES2020 } }).outputText + ' return movementKey;')();
  let ridingSpeed = 450;
  const sendEnv = { Date: FakeDate, RemoteServer, movementKey, MsgType: { UpdateMovement: 1 }, traceHostedSend() {},
    getMovement: (ref) => ({ worldOrCell: 60, pos: [horse.x, 0, horse.z + (ref === player ? saddle : 0)], rot: [0, 0, 0],
      runMode: 'Running', direction: 0, speed: ref === player ? ridingSpeed : 0, healthPercentage: 1 }) };
  const sender = { sp: { storage }, lastMovementSent: new Map(), lastSendMovementMoment: new Map(), moveSeq: 0, ownSpeed: 0,
    controller: { lookupListener: () => ({ ...remote, getWorldModel: () => remote.worldModel }),
      emitter: { emit: (_name, e) => sent.push(e.message) } },
    getInputOwner: (id) => id ? horse : player, getForm: (id) => id ? forms[1] : forms[0],
    sendAnimation() {}, sendAppearance() {}, sendEquipment() {}, sendActorValuePercentage() {}, sendHostAttempts() {} };
  for (const name of ['sendMovement', 'sendInputs']) {
    sender[name] = method('services/services/sendInputsService.ts', name, sendEnv);
  }
  // The server takes the horse's place from the horse and tells everybody.
  const step = () => {
    now += 200;
    horse.x += ridingSpeed * 0.2;
    sent.length = 0;
    sender.sendInputs();
    for (const m of sent.filter((message) => message._refrId === horseId)) {
      forms[1].movement = m.data;
      forms[1].numMovementChanges++;
    }
    draw.call(view, horse, forms[1]);
  };

  forms[1].numMovementChanges++;
  draw.call(view, horse, forms[1]);
  assert.equal(applied, 1, 'a horse nobody here rides stands where the server has it');
  assert.equal(animsOff, true);
  tell(1, own, 'thornswoodMount', horseId);
  tell(2, localHorse, 'thornswoodRider', own);
  assert.equal(forms[1].thornswoodRider, own, 'a placed horse learns who rides it');
  // What the server sent before it had the horse's own move: the rider's height.
  forms[1].movement = { pos: [0, 0, saddle], rot: [0, 0, 0], worldOrCell: 60 };
  forms[1].numMovementChanges++;
  for (let i = 0; i < 50; i++) step();
  assert.equal(horse.z, 0, 'the ridden horse stays on the ground');
  assert.equal(applied, 1, 'nothing but the rider moves the ridden horse in the rider\'s game');
  assert.equal(animsOff, false);
  assert.deepEqual(sent.map((m) => [m._refrId, m.data.pos[2], m.data.speed]), [[undefined, saddle, 450], [horseId, 0, 450]],
    'the horse is sent at its own height, after its rider and as fast');

  // #8843. The owner's game has changed the distance ridden. Replay the
  // sent positions through the observer's own translation. A second penalty
  // here would put the horse behind its rider.
  const movementSource = fs.readFileSync(path.join(root, 'sync/movementApply.ts'), 'utf8')
    .replace(/^import[\s\S]*?;\r?\n/gm, '').replace(/^export /gm, '');
  let witnessX = horse.x, observed;
  const witness = {
    getAngleZ: () => 0,
    translateTo(x, y, z, rx, ry, rz, speed) { witnessX = x; observed = speed; }
  };
  const follow = new Function('Actor', 'ObjectReferenceEx', ts.transpileModule(movementSource, {
    compilerOptions: { target: ts.ScriptTarget.ES2020 } }).outputText + '\nreturn translateTo;')(
    { from: () => null },
    { getPos: () => [witnessX, 0, 0], getDistance: (p, q) => Math.abs(p[0] - q[0]) });
  for (ridingSpeed of [450, 382.5, 382.5, 450]) {
    step();
    const [rider, mount] = sent;
    assert.equal(rider.data.speed, ridingSpeed);
    assert.equal(mount.data.speed, ridingSpeed);
    follow(witness, mount.data, true);
    assert.equal(observed, ridingSpeed, 'the bystander sees the pace measured at the saddle');
    assert.equal(witnessX, rider.data.pos[0]);
  }
  tell(1, own, 'thornswoodMount', null);
  tell(2, localHorse, 'thornswoodRider', null);
  forms[1].numMovementChanges++;
  step();
  assert.deepEqual(sent.map((m) => m._refrId), [undefined], 'a horse got off is sent no more');
  assert.equal(applied, 2, 'and is the server\'s to move again');
  tell(2, 0x68d75, 'thornswoodRider', own);
  assert.equal(forms[1].thornswoodRider, null, 'a property of the form that had this idx before is not put on this one');

  // Off again by the same press: the game's own dismount is blocked with the horse's activation.
  const messages = [], dismounts = [];
  let mount = 0;
  const press = method('services/services/activationService.ts', 'onActivate', {
    LastInvService: 'inv', RemoteServer: 'remote', getInventory() {}, localIdToRemoteId: (id) => id, logTrace() {}, logError() {},
    hasPaidUnlock: () => true,
    ServerLocks: { latched: () => false, get: () => undefined }, MsgType: { Activate: 2 } });
  const service = { sp: { Game: { getPlayer: () => ({ dismount: () => dismounts.push(mount) }) } },
    controller: { lookupListener: (name) => name === 'remote' ? { currentMountForView: (id) => id === 0x14 ? mount : 0 } : {},
      emitter: { emit: (_name, e) => messages.push(e.message.data.target) } } };
  const target = { getFormID: () => localHorse, getOpenState: () => 0, isLocked: () => false };
  const use = () => press.call(service, { caster: { getFormID: () => 0x14 }, target });
  use();
  assert.deepEqual([messages, dismounts], [[localHorse], []], 'getting on is asked of the server');
  mount = localHorse;
  use();
  assert.deepEqual([messages, dismounts], [[localHorse], [localHorse]], 'a press on the ridden horse gets the rider off');
  console.log('PASS: a ridden placed horse keeps its own height, is sent by its rider and lets them off');
}
