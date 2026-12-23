// test-8933-person-rename.js
//
//     node skymp5-client/test-8933-person-rename.js
//
// Thornswood #8933. On the 13 Dec Main playtest a tester's own skills page
// and their side of a container's tabs read the name of the other person in
// their party, Durand Varro.
//
// The cause: every person's base is made for them (applyAppearance), then
// applyTints rewrites that base's form id to the local character's own base,
// 0x7, so the game draws its tint layers. The game reaches a form from a
// script by its form id, and the handle SkyrimPlatform makes for that base is
// made from that id, so after the rewrite every call made on a person's
// base through the script functions lands on the local character's base.
// FormView renamed a person in place (the server sends a name alone when a
// stranger's name becomes known to this game, Thornswood #7476) with
// refr.getBaseObject().setName(name): that renamed the local character.
//
// The fix: a person's new name is put on their reference
// (setDisplayName, force), which is what the game shows for them, and
// nothing is written through their base.
//
// WHAT THIS RUNS. The real formView.ts and modelApplyUtils.ts with their
// TypeScript types taken off, over a stand-in skyrimPlatform in which a base
// reached from a reference is the form its form id names now, as in the
// game. Run it against the code before the change with FORMVIEW=<that file>:
// the local character's name check fails there.
'use strict';

const fs = require('fs');
const path = require('path');

const ROOT = __dirname;
const FORMVIEW = process.env.FORMVIEW || path.join(ROOT, 'src', 'view', 'formView.ts');
const MODELAPPLY = path.join(ROOT, 'src', 'view', 'modelApplyUtils.ts');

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

const NPC = 43;
const WORLD = 0x3c;
const PLAYER_BASE = 0x00000007;

function rig() {
  const w = { forms: {}, nextLocal: 0xff100000, once: [], names: {} };
  // A base: its form id can be rewritten (TESModPlatform.setFormIdUnsafe).
  function base(id, name) {
    const b = {
      id: id, name: name,
      getFormID: function () { return b.id; },
      getType: function () { return NPC; },
      getName: function () { return b.name; },
      setName: function (n) { b.name = n; },
    };
    return b;
  }
  const playerBase = base(PLAYER_BASE, 'Ri\'saad');
  w.forms[PLAYER_BASE] = playerBase;
  w.playerBase = playerBase;
  const worldSpace = { getFormID: function () { return WORLD; } };
  function reference(id, b) {
    const r = {
      displayName: null,
      getFormID: function () { return id; },
      // As the game hands it to a script: the form the base's id names now.
      getBaseObject: function () { return w.forms[b.getFormID()] || null; },
      getWorldSpace: function () { return worldSpace; },
      getParentCell: function () { return null; },
      getPositionX: function () { return 0; }, getPositionY: function () { return 0; }, getPositionZ: function () { return 0; },
      is3DLoaded: function () { return true; }, isDisabled: function () { return false; }, isDeleted: function () { return false; },
      enable: function () { return Promise.resolve(); }, disable: function () { return Promise.resolve(); },
      disableNoWait: function () { }, delete: function () { delete w.forms[id]; },
      getOpenState: function () { return 0; }, setOpen: function () { },
      setAngle: function () { }, setActorValue: function () { }, startDeferredKill: function () { },
      getRace: function () { return null; }, clearKeepOffsetFromActor: function () { }, queueNiNodeUpdate: function () { },
      getDistance: function () { return 100; }, hasLOS: function () { return true; },
      setDisplayName: function (n) { r.displayName = n; return true; },
      getDisplayName: function () { return r.displayName || (b.name || ''); },
      setActorOwner: function () { }, getAnimationVariableBool: function () { return false; },
      wornHasKeyword: function () { return false; }, isHarvested: function () { return false; }, setHarvested: function () { },
      placeAtMe: function (pb) { const nid = w.nextLocal++; return reference(nid, pb); },
    };
    r.actor = true;
    w.forms[id] = r;
    return r;
  }
  const player = reference(0x14, playerBase);
  w.player = player;
  const sp = {
    once: function (ev, fn) { w.once.push(fn); return {}; },
    printConsole: function () { },
    storage: { hosted: [] },
    FormType: { NPC: NPC },
    Game: {
      getPlayer: function () { return player; },
      getFormEx: function (id) { return w.forms[id] || null; },
      getForm: function (id) { return w.forms[id] || null; },
      findClosestActor: function () { return null; },
    },
    ObjectReference: { from: function (f) { return f || null; } },
    Actor: { from: function (f) { return f && f.actor ? f : null; } },
    ActorBase: { from: function (f) { return f || null; } },
    Keyword: { getKeyword: function () { return null; } },
    TESModPlatform: { setWeaponDrawnMode: function () { }, moveRefrToPosition: function () { } },
    NetImmerse: {
      getNodeWorldPositionX: function () { return 0; }, getNodeWorldPositionY: function () { return 0; },
      getNodeWorldPositionZ: function () { return 0; },
    },
    Utility: { getINIInt: function () { return 1000; }, wait: function () { return new Promise(function () { }); } },
    worldPointToScreenPoint: function () { return [[0.5, 0.5, 0.5]]; },
    createText: function (x, y, text) { const id = Object.keys(w.names).length + 1; w.names[id] = text; return id; },
    setTextPos: function () { },
    setTextSize: function () { },
    setTextString: function (id, text) { w.names[id] = text; },
    destroyText: function (id) { delete w.names[id]; },
  };
  function GamemodeUpdateService() { }
  function WorldCleanerService() { }
  const gamemode = { setFormViewArray: function () { }, setI: function () { }, updateNeighbor: function () { }, hasNeighborWork: function () { return false; } };
  const cleaner = { modWcProtection: function () { } };
  const controller = {
    lookupListener: function (k) { return k === GamemodeUpdateService ? gamemode : cleaner; },
    emitter: { emit: function () { } },
  };
  const holder = {
    getWorldOrCell: function () { return WORLD; },
    getCrosshairRefId: function () { return 0; },
    isInJumpState: function () { return false; },
  };
  const common = {
    skyrimPlatform: sp,
    '../logging': { logTrace: function () { }, logError: function () { } },
    '../sync/inventory': { applyInventory: function () { }, getInventory: function () { return { entries: [] }; } },
  };
  const ModelApplyUtils = load(MODELAPPLY, common).ModelApplyUtils;
  const stubs = Object.assign({}, common, {
    // A person's own base, named, and then (as applyTints does once they are
    // drawn) given the local character's base id.
    '../sync/appearance': {
      applyAppearance: function (app) {
        const own = base(w.nextLocal++, app.name || ' ');
        w.forms[own.id] = own;
        w.lastPersonBase = own;
        delete w.forms[own.id];
        own.id = PLAYER_BASE;
        return { getFormID: function () { return PLAYER_BASE; } };
      },
    },
    '../sync/animation': { setDefaultAnimsDisabled: function () { }, applyAnimation: function () { } },
    '../sync/equipment': { isBadMenuShown: function () { return false; }, applyEquipment: function () { return true; }, wornList: function () { return ''; } },
    '../sync/movementApply': { applyMovement: function () { } },
    '../sync/movementGet': { getMovement: function () { return { worldOrCell: WORLD }; } },
    '../sync/actorvalues': { setActorValuePercentage: function () { } },
    '../lib/errors': { RespawnNeededError: function RespawnNeededError() { } },
    './spawnProcess': { SpawnProcess: function (app, pos, id, done) { done(); } },
    './spawnTrace': { traceSpawnChosen: function () { }, traceRespawnNeeded: function () { } },
    '../extensions/objectReferenceEx': {
      ObjectReferenceEx: {
        getWorldOrCell: function (self) { const ws = self.getWorldSpace(); return ws ? ws.getFormID() : 0; },
        getPos: function () { return [0, 0, 0]; },
        dealWithRef: function () { },
      },
    },
    './playerCharacterDataHolder': { PlayerCharacterDataHolder: holder },
    './hostAttempts': { lastTryHost: {}, tryHost: function () { } },
    './modelApplyUtils': { ModelApplyUtils: ModelApplyUtils },
    './worldViewMisc': { localIdToRemoteId: function (id) { return id; } },
    '../services/spApiInteractor': { SpApiInteractor: { getControllerInstance: function () { return controller; } } },
    '../services/services/worldCleanerService': { WorldCleanerService: WorldCleanerService },
    '../services/services/gamemodeUpdateService': { GamemodeUpdateService: GamemodeUpdateService },
  });
  // The real name over a head (Thornswood #9832), over the same game.
  stubs['./screenResolution'] = load(path.join(ROOT, 'src', 'view', 'screenResolution.ts'), stubs);
  stubs['./nameTag'] = load(path.join(ROOT, 'src', 'view', 'nameTag.ts'), stubs);
  w.FormView = load(FORMVIEW, stubs).FormView;
  w.flush = function () { w.once.splice(0).forEach(function (fn) { fn(); }); };
  return w;
}

function person(name, changes) {
  return {
    refrId: 0xff000200, movement: { worldOrCell: WORLD, pos: [0, 0, 0], rot: [0, 0, 0], isWeapDrawn: false },
    numMovementChanges: 1, isHostedByOther: true, numChanges: changes,
    appearance: { name: name, raceId: 0x13745, isFemale: false, weight: 50, headpartIds: [], tints: [], options: [], presets: [] },
    numAppearanceChanges: changes, equipment: { numChanges: 1, inv: { entries: [] } },
  };
}

try {
  const w = rig();
  const view = new w.FormView(0xff000200);
  view.update(person('Stranger', 1));
  w.flush();
  view.update(person('Stranger', 1));
  w.flush();
  const local = view.getLocalRefrId();
  yes('the other person is drawn', !!local && !!w.forms[local]);
  yes('their base carries the local character\'s base id once drawn, as applyTints leaves it',
    !!w.lastPersonBase && w.lastPersonBase.getFormID() === PLAYER_BASE);
  // The server sends their name alone: this game now knows who they are.
  view.update(person('Durand Varro', 2));
  w.flush();
  yes('the local character keeps its own name (was: the other person\'s): ' + w.playerBase.name,
    w.playerBase.name === 'Ri\'saad');
  yes('the other person is shown by their new name', w.forms[local] && w.forms[local].displayName === 'Durand Varro');
} catch (e) {
  fail++; console.log('FAIL  the rename run: ' + (e && e.stack || e));
}

// Nothing else in the views writes through a person's base.
{
  const src = fs.readFileSync(FORMVIEW, 'utf8');
  yes('formView.ts writes no name through a base reached from a reference',
    !/getBaseObject\(\)\??\.setName\(/.test(src));
}

console.log('\n' + pass + ' passed, ' + fail + ' failed');
process.exit(fail ? 1 : 0);
