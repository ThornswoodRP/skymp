// Thornswood #1932. Replays the teleports the client received on dev on
// 5 Oct 2026 through the client code that handles them
// (RemoteServer.onTeleportMessage, RagdollService and
// SendInputsService.sendMovement, copied out of skymp5-client/src and
// compiled with TypeScript) against stand-ins for the game.
//
// Measured in skyrim-platform.log: 233 "Teleporting id 2 refrId 14" to one
// spot between 11:51:20.001 and 11:51:20.535, and nothing after 20.890.
// Each of them started a ragdoll removal (a latent Papyrus call) and, when
// that returned, a MoveTo of the own character.
//
// Usage: node test_teleport_flood_client.js [engine root] [typescript dir] [revision]
// The engine root defaults to this checkout and the TypeScript to the
// client's own node_modules, so ctest can run it with no arguments (#1970).
// With a revision the sources are read from git at that revision instead of
// the working tree (the "before" run of the regression).
// Exit code 0 when the counts are the ones the fix promises, 1 otherwise.
'use strict';
const fs = require('fs');
const path = require('path');
const { execFileSync } = require('child_process');

const [rootArg, tsArg, rev] = process.argv.slice(2);
const root = rootArg || path.join(__dirname, '../../..');
const tsDir = tsArg || path.join(root, 'skymp5-client', 'node_modules', 'typescript');
const ts = require(tsDir);
const read = (name) => {
  const rel = `skymp5-client/src/services/services/${name}`;
  const text = rev
    ? execFileSync('git', ['-C', root, 'show', `${rev}:${rel}`], { maxBuffer: 1 << 26 }).toString('utf8')
    : fs.readFileSync(path.join(root, rel), 'utf8');
  return text.replace(/\r\n/g, '\n');
};
console.log(`client code from ${root}${rev ? ' at ' + rev : ''}`);

function blockAt(source, signature, file) {
  const at = source.indexOf(signature);
  if (at < 0) return null;
  const start = source.lastIndexOf('\n', at) + 1;
  const open = source.indexOf('{', at);
  let depth = 1;
  let end = open + 1;
  while (depth > 0 && end < source.length) {
    if (source[end] === '{') depth++;
    if (source[end] === '}') depth--;
    end++;
  }
  if (depth) throw new Error(`unterminated ${signature} in ${file}`);
  // an arrow-function property ends with "};"
  if (source[end] === ';') end++;
  return source.slice(start, end) + '\n';
}
const need = (x, what) => { if (x === null) throw new Error(`missing ${what}`); return x; };
const lineWith = (source, text) => {
  const at = source.indexOf(text);
  if (at < 0) return '';
  return source.slice(source.lastIndexOf('\n', at) + 1, source.indexOf('\n', at) + 1);
};
const compile = (code) => ts.transpileModule(code, {
  compilerOptions: { target: ts.ScriptTarget.ES2019, module: ts.ModuleKind.None, strict: false },
}).outputText;

const remote = read('remoteServer.ts');
const remoteClass =
  lineWith(remote, 'const carriedOutTeleportSeqKey') +
  'class RemoteServerUnderTest extends RemoteServerBase {\n' +
  lineWith(remote, 'private teleportsOnTheirWay') +
  lineWith(remote, 'private ownerSpawnEpoch') +
  (blockAt(remote, '  private releaseOwnerInventory(', 'remoteServer.ts') || '') +
  (blockAt(remote, '  private cancelOwnerSpawn(', 'remoteServer.ts') || '') +
  (blockAt(remote, '  private onPlayerPosition(', 'remoteServer.ts') || '') +
  (blockAt(remote, '  private onFerryCarryPose(', 'remoteServer.ts') || '') +
  need(blockAt(remote, '  private onTeleportMessage(', 'remoteServer.ts'), 'onTeleportMessage') +
  need(blockAt(remote, '  private handleConnectionAccepted(', 'remoteServer.ts'), 'handleConnectionAccepted') +
  (blockAt(remote, '  getCarriedOutTeleportSeq(', 'remoteServer.ts') || '') +
  '}\nreturn RemoteServerUnderTest;\n';

const ragdoll = read('ragdollService.ts');
const ragdollStart = ragdoll.indexOf('export class RagdollService');
if (ragdollStart < 0) throw new Error('missing RagdollService');
const ragdollClass = ragdoll.slice(ragdollStart).replace('export class', 'class') + '\nreturn RagdollService;\n';

const inputs = read('sendInputsService.ts');
// Since Thornswood #6247 a move is sent when it changes: the key of what
// was sent last (movementKey, module level) and the state it keeps.
const movementKeyFn = blockAt(inputs, 'const movementKey = ', 'sendInputsService.ts');
const inputsClass =
  (movementKeyFn ? movementKeyFn + ';\n' : '') +
  'class SendInputsUnderTest extends SendInputsBase {\n' +
  (movementKeyFn ? lineWith(inputs, 'private lastMovementSent') + lineWith(inputs, 'private moveSeq') : '') +
  need(blockAt(inputs, '    private sendMovement(', 'sendInputsService.ts'), 'sendMovement') +
  '}\nreturn SendInputsUnderTest;\n';

// ---- stand-ins for the game ----
let frameQueue = [];
const once = (event, f) => { if (event !== 'update') throw new Error(event); frameQueue.push(f); };
const frame = () => { const run = frameQueue; frameQueue = []; run.forEach((f) => f()); };
const flushPromises = async () => { for (let i = 0; i < 5; i++) await Promise.resolve(); };

const count = { teleportingLines: 0, latentCalls: 0, moves: 0, damageMultWrites: 0 };
let pendingLatent = [];
let lastMove = null;
let loaded = true;
let loading = false;
let now = 1000;
let playerAvailable = true;
const seat = { horse: 0, rider: 0, camera: false, transitioning: false };
let dismounts = 0;
const character = {
  dismount: () => { dismounts++; return dismounts > 1; },
  is3DLoaded: () => loaded,
  getFormID: () => 0x14,
  forceRemoveRagdollFromWorld: () => {
    count.latentCalls++;
    return new Promise((resolve) => pendingLatent.push(resolve));
  },
};
const resolveLatent = async (n) => {
  const now = pendingLatent.splice(0, n === undefined ? pendingLatent.length : n);
  now.forEach((r) => r());
  await flushPromises();
};
let hosted = { getFormID: () => 0xff000093 };
const Game = {
  getPlayer: () => playerAvailable ? character : null,
  getFormEx: (id) => id === 0x14 ? Game.getPlayer() : id === hosted.getFormID() ? hosted : { formId: id },
  setGameSettingFloat: () => { count.damageMultWrites++; },
};
const stubs = {
  once, Game,
  Date: { now: () => now },
  Ui: { isMenuOpen: (name) => name === 'Loading Menu' && loading },
  PlayerPositionEventType: { PreCellTransition: 0, CellTransitionFinish: 4 },
  getObjectReference: (id) => (id === 8 ? hosted : null),
  logTrace: (_self, ...args) => { if (String(args[0]).startsWith('Teleporting')) count.teleportingLines++; },
  logError: () => {},
  TESModPlatform: {
    carryFerryPlayer: () => true,
    moveRefrToPosition: (refr, cell, world, x, y, z) => { count.moves++; lastMove = { refr, x, y, z }; },
  },
  ObjectReference: { from: (x) => x },
  Cell: { from: (x) => x },
  WorldSpace: { from: (x) => x },
  Actor: { from: (x) => (x && x.forceRemoveRagdollFromWorld ? x : null) },
};
// Missing storage keys in the game are functions rather than undefined.
require('vm').runInNewContext(fs.readFileSync(path.join(root,
  'skyrim-platform/src/platform_se/skyrim_platform/assets/storageProxy.js'), 'utf8'))(stubs);
const controller = {
  once, on() {},
  lookupListener: (cls) => cls === stubs.RagdollService ? ragdollService :
    cls === stubs.WorldCleanerService ? cleaner : remoteServer,
  emitter: { on() {}, emit: (name, e) => { if (name === 'sendMessageWithRefrId') sentMovement.push(e.message); } },
};
class ClientListener {}
stubs.ClientListener = ClientListener;
const cleanerText = read('worldCleanerService.ts');
const cleanerClass = cleanerText.slice(cleanerText.indexOf('export class WorldCleanerService'))
  .replace('export class', 'class') + '\nreturn WorldCleanerService;\n';
stubs.WorldCleanerService = new Function(...Object.keys(stubs), compile(cleanerClass))(...Object.values(stubs));
stubs.RagdollService = new Function(...Object.keys(stubs), compile(ragdollClass))(...Object.values(stubs));
const stormResets = [];
class RemoteServerBase {
  constructor() {
    this.controller = controller;
    this.worldModel = { forms: [] };
    this.sp = { getMountInteraction: id => {
      if (id !== 0x14) throw new Error('only the owner waits for the local camera');
      return playerAvailable ? seat : null;
    }, setMountedStorm: (horse, penalty) => stormResets.push([horse, penalty]) };
  }
  getIdManager() { return { getId: (idx) => idx }; }
  getMyActorIndex() { return 7; }
  getMyRemoteRefrId() { return 0xff000072; }
  mountAttempts = new Map();
  mountedLocals = new Map();
  setSpellcastingRobes() {}
}
stubs.RemoteServerBase = RemoteServerBase;
const RemoteServerUnderTest = new Function(...Object.keys(stubs), compile(remoteClass))(...Object.values(stubs));
const ragdollService = new stubs.RagdollService({ Game }, controller);
const remoteServer = new RemoteServerUnderTest();
const cleaner = new stubs.WorldCleanerService({ Game, Actor: stubs.Actor,
  getMountInteraction: remoteServer.sp.getMountInteraction }, controller);
if (!remoteServer.teleportsOnTheirWay) remoteServer.teleportsOnTheirWay = new Map();
frame(); // RagdollService's first update writes the settings once
count.damageMultWrites = 0;

const sentMovement = [];
class SendInputsBase {
  constructor() { this.controller = controller; this.lastSendMovementMoment = new Map(); }
  getInputOwner(refrId) { return refrId ? { getFormID: () => refrId } : character; }
}
let sample;
const inputStubs = {
  Date: stubs.Date,
  SendInputsBase,
  MsgType: { UpdateMovement: 7 },
  getMovement: () => ({ ...sample, rot: [0, 0, 0] }),
  RemoteServer: {},
};
const SendInputsUnderTest = new Function(...Object.keys(inputStubs), compile(inputsClass))(...Object.values(inputStubs));
const sendInputs = new SendInputsUnderTest();

// ---- the replay ----
let failures = 0;
const expect = (what, got, want) => {
  const ok = JSON.stringify(got) === JSON.stringify(want);
  console.log(`${what.padEnd(78)} ${String(JSON.stringify(got)).padStart(6)} (want ${JSON.stringify(want)})${ok ? '' : '  FAIL'}`);
  if (!ok) failures++;
};
const spot = [25669.69921875, -7632.927734375, -3237.4365234375];
const teleport2 = (seq, x) => ({ t: 31, pos: [x, spot[1], spot[2]], rot: [0, 0, 0], worldOrCell: 0x1a26f, teleportSeq: seq });

(async () => {
  // The door's TeleportMessage (it names the own character's idx) and the
  // 232 TeleportMessage2 behind it, handled over several frames before any
  // ragdoll removal has returned.
  for (let i = 0; i < 233; i++) {
    const message = teleport2(1000 + i, spot[0] + (i === 232 ? 1 : 0));
    if (i === 0) message.idx = 7; // getMyActorIndex() of the stand-in
    remoteServer.onTeleportMessage({ message });
    if (i % 6 === 5) frame();
  }
  frame();
  expect('"Teleporting" lines logged (one per message received)', count.teleportingLines, 233);
  expect('ragdoll removals started (latent Papyrus calls)', count.latentCalls, 1);
  // The VM finishes the removals; the moves run on the next update.
  await resolveLatent();
  frame();
  expect('moves of the own character', count.moves, 1);
  expect('the move goes to the newest destination', lastMove && lastMove.x, spot[0] + 1);
  expect('game setting writes (6 per removal start, 6 per finish)', count.damageMultWrites, 12);
  expect('teleport number echoed in the next movement packet',
    remoteServer.getCarriedOutTeleportSeq ? remoteServer.getCarriedOutTeleportSeq() : null, 1232);

  // The movement packet carries the number for the client's own character
  // only.
  sample = { worldOrCell: 0x1a26f, pos: spot };
  sendInputs.sendMovement(undefined, undefined);
  sendInputs.sendMovement(0xff000abc, undefined);
  expect('teleportSeq in the own character\'s movement packet',
    sentMovement[0] && sentMovement[0].data.teleportSeq, 1232);
  expect('teleportSeq in a hosted actor\'s movement packet (none)',
    sentMovement[1] ? sentMovement[1].data.teleportSeq === undefined : false, true);

  // A teleport after that move starts its own removal and move.
  remoteServer.onTeleportMessage({ message: teleport2(1300, spot[0] + 50) });
  frame();
  await resolveLatent();
  frame();
  expect('removals and moves after one more teleport', [count.latentCalls, count.moves], [2, 2]);

  // A connection change while a move is on its way: the old connection's
  // move is dropped and the echo starts again at 0.
  remoteServer.onTeleportMessage({ message: teleport2(1400, spot[0] + 99) });
  frame();
  remoteServer.handleConnectionAccepted();
  await resolveLatent();
  frame();
  expect('the old mount loses its weather penalty on reconnect', stormResets, [[0, 0]]);
  expect('moves after a connection change in the middle of one', count.moves, 2);
  expect('echo after the connection change',
    remoteServer.getCarriedOutTeleportSeq ? remoteServer.getCarriedOutTeleportSeq() : null, 0);

  // #8752. The world Skyrim samples can still be Tamriel when MoveTo
  // returns for the Windhelm gate. Consecutive calls here are send slots,
  // including a long load and a transition with no loading menu at all.
  const door = (seq) => ({ ...teleport2(seq, 0), idx: 7, worldOrCell: 0x1691d,
    pos: [139169.765625, 41291.984375, -12451.667] });
  const enter = async (seq) => {
    remoteServer.onTeleportMessage({ message: door(seq) });
    frame();
    await resolveLatent();
    frame();
  };
  const move = (worldOrCell, pos = door(0).pos, delta = 150) => {
    now += delta;
    sample = { worldOrCell, pos };
    const before = sentMovement.length;
    sendInputs.sendMovement(undefined, undefined);
    return sentMovement.length === before ? null : sentMovement[before].data.teleportSeq;
  };
  const phase = (n) => remoteServer.onPlayerPosition?.(n);
  expect('the client passes Skyrim position events to the handler',
    /controller\.on\("positionPlayer", e => this\.onPlayerPosition\(e\.eventType\)\)/.test(remote), true);
  loading = true;
  expect('no order in SP storage leaves normal packets alone', move(0x3c), 0);
  loading = false;
  await enter(1500);
  expect('no acknowledgement from the old world before the first load event', move(0x3c), null);
  phase(0);
  loading = true;
  expect('a long load cannot release the old world', move(0x3c, spot, 16000), null);
  expect('a world change before the old coordinates settle does not count', move(0x1691d, spot), null);
  loading = false;
  loaded = false;
  phase(4);
  expect('a missing 3D player cannot confirm arrival', move(0x1691d), null);
  loaded = true;
  expect('the first loaded movement in Windhelm confirms arrival', move(0x1691d), 1500);
  expect('walking away after arrival is an ordinary move', move(0x1691d, spot), 1500);
  await enter(1600);
  phase(0);
  expect('a transient destination before phase 4 cannot confirm arrival', move(0x1691d), null);
  expect('a transition without a menu still holds stale movement', move(0x3c, spot, 2200), null);
  phase(4);
  expect('a delayed old sample after finish is not an arrival', move(0x3c), null);
  expect('the destination can now be sent', move(0x1691d), 1600);
  await enter(1700);
  expect('a move that never starts can still be corrected by the server', move(0x3c, spot, 5000), 1700);
  await enter(1800);
  expect('a newer order replaces the pending destination', move(0x3c), null);
  await enter(1801);
  expect('arrival acknowledges only the latest number', move(0x1691d), 1801);

  await enter(1810);
  phase(0);
  loading = true;
  expect('a slow loading screen still holds movement', move(0x3c, spot, 60000), null);
  loading = false;
  expect('missing finish event during load keeps a grace period', move(0x3c), null);
  expect('a lost finish event cannot permanently freeze a loaded player', move(0x1691d, door(0).pos, 31000), 1810);

  remoteServer.onTeleportMessage({ message: door(1812) });
  remoteServer.onTeleportMessage({ message: door(1811) });
  remoteServer.onTeleportMessage({ message: door(1800) });
  frame();
  await resolveLatent();
  frame();
  expect('an older replay cannot replace a queued newer move', move(0x1691d), 1812);

  // A connection can end before the scheduled update, or while the old
  // cleanup waits for Papyrus. Local id 0x14 is reused by every character.
  await enter(1813);
  phase(0);
  let before = count.moves;
  remoteServer.onTeleportMessage({ message: door(1900) });
  remoteServer.handleConnectionAccepted();
  frame();
  await resolveLatent();
  frame();
  expect('an old packet queued before the first update cannot move a new player', count.moves, before);
  expect('the new connection starts without an acknowledgement', move(0x3c), 0);
  before = count.moves;
  remoteServer.onTeleportMessage({ message: door(2000) });
  frame();
  remoteServer.handleConnectionAccepted();
  remoteServer.onTeleportMessage({ message: door(1) });
  frame();
  await resolveLatent(1);
  frame();
  expect('old cleanup cannot consume the new character move', count.moves, before);
  await resolveLatent();
  frame();
  expect('the new cleanup moves its character once', count.moves, before + 1);
  expect('new connection can start with a lower sequence', move(0x1691d), 1);
  await enter(2);
  expect('a sample with no cell while loading cannot reach the server', move(0, spot, 5000), null);
  expect('a newly ready character does not immediately echo a stale sample', move(0x3c), null);

  remoteServer.onFerryCarryPose({ refrId: 0xff000072 }, teleport2(3, 0));
  frame();
  expect('a later successful ferry step supersedes a door target', move(0x1a26f, spot), 3);

  before = count.moves;
  remoteServer.getMyActorIndex = () => -1;
  remoteServer.getIdManager = () => ({ getId: () => -1 });
  await enter(4);
  expect('no local move for an unknown actor during a character change', count.moves, before);
  expect('an unknown actor cannot consume its movement number', move(0x1a26f), 3);

  // #11207. Whiterun gate, Dec 24. The gate orders the rider outside
  // before Skyrim has detached the horse and released its camera.
  remoteServer.getMyActorIndex = () => 7;
  remoteServer.getIdManager = () => ({ getId: idx => idx });
  remoteServer.worldModel.forms[8] = {};
  seat.horse = 0xff000e83; seat.camera = true;
  before = count.moves;
  const originalCleanups = count.latentCalls;
  await enter(4);
  expect('no move while the player is attached', count.moves, before);
  expect('the gate requests dismount', dismounts, 1);
  expect('the gate order remains outstanding', remoteServer.getCarriedOutTeleportSeq(), 3);
  remoteServer.onTeleportMessage({ message: { ...door(5), pos: [567, 42, 8] } });
  remoteServer.onTeleportMessage({ message: door(4) });
  remoteServer.onTeleportMessage({ message: { ...door(6), idx: 8 } });
  frame();
  expect('an observer moves independently', count.moves, before + 1);
  now += 600; frame();
  expect('the first refused dismount is retried', dismounts, 2);
  seat.transitioning = true;
  now += 1500; frame();
  expect('no repeated requests during native dismount', dismounts, 2);
  seat.horse = 0;
  seat.transitioning = false;
  now += 60000; frame();
  expect('elapsed time cannot release the horse camera', count.moves, before + 1);
  seat.camera = false;
  seat.transitioning = true;
  frame();
  expect('wait for the remaining transition too', count.moves, before + 1);
  seat.transitioning = false;
  frame(); await resolveLatent(); frame();
  expect('only the latest gate order is applied', [count.moves, lastMove.x], [before + 2, 567]);
  expect('one latent call for both owner orders', count.latentCalls, originalCleanups + 1);
  expect('the latest order is carried out', remoteServer.getCarriedOutTeleportSeq(), 5);

  before = count.moves;
  playerAvailable = false;
  await enter(6);
  expect('no move with a missing player', count.moves, before);
  playerAvailable = true;
  frame(); await resolveLatent(); frame();
  expect('the present player receives the order', count.moves, before + 1);

  remoteServer.onTeleportMessage({ message: door(7) });
  frame(); seat.camera = true;
  await resolveLatent(); frame();
  expect('recheck the camera after latent cleanup', count.moves, before + 1);
  remoteServer.onFerryCarryPose({ refrId: 0xff000072 }, teleport2(8, 0));
  frame(); seat.camera = false; frame();
  expect('a completed ferry order supersedes the waiting door', count.moves, before + 1);
  expect('no stranded move after the ferry', remoteServer.teleportsOnTheirWay.size, 0);

  // A new order can arrive after the latent callback was scheduled
  // but before that frame's update. Callbacks need not run in send order.
  remoteServer.onTeleportMessage({ message: door(9) });
  frame(); seat.camera = true; await resolveLatent(); frame();
  remoteServer.onTeleportMessage({ message: { ...door(10), pos: [700, 2, 3] } });
  seat.camera = false;
  frame(); await resolveLatent(); frame();
  expect('camera release and replacement on the same update do not move twice',
    [count.moves, lastMove.x], [before + 2, 700]);

  seat.camera = true;
  await enter(11);
  remoteServer.handleConnectionAccepted();
  seat.camera = false;
  await enter(1);
  frame(); await resolveLatent(); frame();
  expect('a stale dismount completion cannot teleport the next character', count.moves, before + 3);
  expect('a fresh connection can reuse the same player ID', remoteServer.getCarriedOutTeleportSeq(), 1);

  // A hosted actor's slot and even its local reference number can be
  // reused while another actor's removal is still in the VM.
  const npcMove = x => remoteServer.onTeleportMessage({ message: { ...door(12), idx: 8, pos: [x, 2, 3] } });
  const replaceNpc = (id = 0xff000093) => {
    remoteServer.worldModel.forms[8] = {};
    hosted = { ...character, getFormID: () => id };
  };
  before = count.moves;
  replaceNpc(); npcMove(800); replaceNpc(); frame();
  expect('slot reused before update never starts the old cleanup', pendingLatent.length, 0);
  await resolveLatent(); frame();
  expect('no stale move at a recycled slot', count.moves, before);

  npcMove(801); frame();
  replaceNpc(); npcMove(802); frame();
  expect('a replacement actor has its own pending cleanup', pendingLatent.length, 2);
  await resolveLatent(1); frame();
  expect('a stale cleanup cannot move or discard the new actor', [count.moves, remoteServer.teleportsOnTheirWay.size], [before, 1]);
  await resolveLatent(); frame();
  expect('the replacement takes its own move once', [count.moves, lastMove.x], [before + 1, 802]);

  npcMove(803); frame();
  hosted = { ...hosted, getFormID: () => 0xff000094 };
  await resolveLatent(); frame();
  expect('a refreshed view drops the old local move', [count.moves, remoteServer.teleportsOnTheirWay.size], [before + 1, 0]);
  npcMove(804); frame(); npcMove(805); frame();
  expect('the same model and view still share one cleanup', pendingLatent.length, 1);
  await resolveLatent(); frame();
  expect('a continuing actor gets only the newest move', [count.moves, lastMove.x], [before + 2, 805]);

  console.log(failures ? 'FAIL' : 'PASS');
  process.exit(failures ? 1 : 0);
})().catch((e) => { console.error(e); process.exit(1); });
