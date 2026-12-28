// test-door-block-on-load.js
//
//     node skymp5-client/test-door-block-on-load.js
//
// Thornswood #7470. A door the server streams is blocked by dealWithRef, so a
// press goes to the server and the server moves the person. formView.ts ran
// dealWithRef only on the frame the view learned its reference id, and only
// when the reference was loaded in that frame. Views are made again after
// every loading screen while the new cell is still loading, so those doors
// were never blocked: Skyrim took the press, loaded the room here, the server
// was never told, and it put the person back on the doorstep.
//
// The fix: deal with the reference on the frame it is loaded, once per load.
//
// WHAT THIS RUNS. The real formView.ts with its types stripped, over stand-ins
// for skyrimPlatform and the client's modules. Run it against the code before
// the change with FORMVIEW=<that file>: the "loaded later" and "loaded again"
// cases fail there.
'use strict';

const fs = require('fs');
const path = require('path');

const FORMVIEW = process.env.FORMVIEW || path.join(__dirname, 'src', 'view', 'formView.ts');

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

const DOOR_TYPE = 29;
const DOOR = 0x00017762;   // the Riverwood door pressed on main, 28 Nov 2026
const BASE = 0x00029cb0;

function rig() {
  const w = { forms: {}, dealt: [] };
  const base = { getFormID: function () { return BASE; }, getType: function () { return DOOR_TYPE; } };
  w.loadDoor = function () {
    // A new object each load, as the game makes one. Anything else applyAll
    // asks of a door answers false.
    const known = { getFormID: function () { return DOOR; }, getBaseObject: function () { return base; } };
    w.forms[DOOR] = new Proxy(known, { get: function (t, k) { return k in t ? t[k] : function () { return false; }; } });
  };
  w.unloadDoor = function () { delete w.forms[DOOR]; };
  const sp = {
    once: function () { return {}; },
    printConsole: function () { },
    destroyText: function () { },
    storage: {},
    Game: { getPlayer: function () { return null; }, getFormEx: function (id) { return w.forms[id] || null; } },
    ObjectReference: { from: function (f) { return f || null; } },
    Actor: { from: function () { return null; } },
    TESModPlatform: { setWeaponDrawnMode: function () { } },
    FormType: { NPC: 43, Door: DOOR_TYPE },
    Utility: {},
  };
  const neighbour = { updateNeighbor: function () { } };
  const controller = { lookupListener: function () { return neighbour; } };
  const noop = function () { };
  const stubs = {
    skyrimPlatform: sp,
    '../extensions/objectReferenceEx': { ObjectReferenceEx: { dealWithRef: function (refr) { w.dealt.push(refr); } } },
    '../services/spApiInteractor': { SpApiInteractor: { getControllerInstance: function () { return controller; } } },
    './modelApplyUtils': { ModelApplyUtils: {
      applyModelIsOpen: noop, applyModelNodeScale: noop, applyModelNodeTextureSet: noop, applyModelInventory: noop,
      applyModelIsLocked: noop, applyModelLockLatch: noop, applyModelLockLevel: noop,
    } },
    './playerCharacterDataHolder': { PlayerCharacterDataHolder: { getCrosshairRefId: function () { return 0; } } },
    '../sync/animation': { setDefaultAnimsDisabled: noop, applyAnimation: noop },
    '../sync/equipment': { isBadMenuShown: function () { return false; } },
    './worldViewMisc': { localIdToRemoteId: function (id) { return id; } },
  };
  stubs['../extensions/formTypeEx'] = load(path.join(__dirname, 'src', 'extensions', 'formTypeEx.ts'), stubs);
  w.FormView = load(FORMVIEW, stubs).FormView;
  w.model = function () { return { refrId: DOOR, baseId: BASE, isOpen: false, numAppearanceChanges: 0 }; };
  return w;
}

function run(what, fn) {
  try { fn(); } catch (e) { fail++; console.log('FAIL  ' + what + ': ' + (e && e.stack || e)); }
}

run('a door already loaded when its view is made', function () {
  const w = rig();
  w.loadDoor();
  const view = new w.FormView(DOOR);
  view.update(w.model());
  yes('it is dealt with on the first frame (' + w.dealt.length + ' time(s))', w.dealt.length === 1);
  for (let i = 0; i < 5; i++) { view.update(w.model()); }
  yes('and not again while it stays loaded (' + w.dealt.length + ' time(s) in six frames)', w.dealt.length === 1);
});

run('a door that loads after its view is made (the cell after a loading screen)', function () {
  const w = rig();
  const view = new w.FormView(DOOR);
  view.update(w.model());
  view.update(w.model());
  yes('nothing is dealt with while it is not loaded', w.dealt.length === 0);
  w.loadDoor();
  view.update(w.model());
  yes('it is dealt with on the frame it loads (' + w.dealt.length + ' time(s))', w.dealt.length === 1 && w.dealt[0] === w.forms[DOOR]);
  view.update(w.model());
  yes('and once only', w.dealt.length === 1);
});

run('a door that unloads and loads again', function () {
  const w = rig();
  w.loadDoor();
  const view = new w.FormView(DOOR);
  view.update(w.model());
  w.unloadDoor();
  view.update(w.model());
  w.loadDoor();
  view.update(w.model());
  yes('the reference loaded again is dealt with too (' + w.dealt.length + ' time(s))', w.dealt.length === 2 && w.dealt[1] === w.forms[DOOR]);
});

console.log((fail ? 'FAIL' : 'PASS') + '  test-door-block-on-load: ' + pass + ' passed, ' + fail + ' failed');
process.exit(fail ? 1 : 0);
