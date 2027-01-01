// test-placed-refs-on-cell-load.js
//
//     node skymp5-client/test-placed-refs-on-cell-load.js
//
// Thornswood #6253. The server held every placed reference of the kinds a
// person can press, and sent a CreateActor for each one near a person,
// changed or not: 316 at Whiterun's gate, up to 655 in Solitude, read from
// the five masters. For a placed reference that is not an actor or a door
// the message's only lasting work here was ObjectReferenceEx.dealWithRef,
// which blocks presses so they go to the server. The server now sends only
// the references that differ from the plugins, so the client deals with the
// rest itself as each cell loads, by the rules the server uses to pick what
// it holds (WorldState::AttachEspmRecord).
//
// WHAT THIS RUNS. The real objectReferenceEx.ts with its types stripped,
// over a stand-in for skyrimPlatform and a cell holding one reference of
// each kind. It checks which references dealWithPlacedRefs dealt with, and
// that remoteServer.ts calls it on every cell that finishes loading. Run it
// against the code before the change with OBJECTREFERENCEEX=<that file>:
// every case fails there, as nothing dealt with a reference on a cell load.
'use strict';

const fs = require('fs');
const path = require('path');

const OBJECTREFERENCEEX = process.env.OBJECTREFERENCEEX ||
  path.join(__dirname, 'src', 'extensions', 'objectReferenceEx.ts');
const REMOTESERVER = path.join(__dirname, 'src', 'services', 'services', 'remoteServer.ts');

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
  js = js.replace(/^import\s+\*\s+as\s+(\w+)\s+from\s+["']([^"']+)["'];?/gm, function (m, name, from) {
    return 'const ' + name + ' = __stub(' + JSON.stringify(from) + ');';
  });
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

// skyrimPlatform's FormType numbers.
const T = {
  ScrollItem: 23, Activator: 24, Armor: 26, Book: 27, Container: 28, Door: 29,
  Ingredient: 30, Light: 31, Misc: 32, Tree: 38, Flora: 39, Furniture: 40,
  Weapon: 41, Ammo: 42, NPC: 43, Key: 45, Potion: 46, SoulGem: 52,
};

function rig() {
  const w = { blocked: new Map(), refs: [] };
  const base = function (id, type, ingredient) {
    return { getFormID: function () { return id; }, getType: function () { return type; }, ingredient: ingredient };
  };
  w.add = function (name, id, type, opts) {
    opts = opts || {};
    const b = base(opts.baseId || 0x1000 + w.refs.length, type, opts.ingredient === undefined ? null : opts.ingredient);
    const refr = {
      name: name, type: type,
      getFormID: function () { return id; },
      getBaseObject: function () { return b; },
      isDisabled: function () { return !!opts.disabled; },
      isLocked: function () { return !!opts.locked; },
      blockActivation: function (on) { w.blocked.set(name, on); },
      setMotionType: function () { },
    };
    w.refs.push(refr);
    return refr;
  };
  w.cell = {
    getNumRefs: function (type) { return w.refs.filter(function (r) { return r.type === type; }).length; },
    getNthRef: function (n, type) { return w.refs.filter(function (r) { return r.type === type; })[n] || null; },
  };
  const fromBase = function (b) { return b ? { getIngredient: function () { return b.ingredient; } } : null; };
  const sp = {
    FormType: T,
    MotionType: { Keyframed: 4 },
    Flora: { from: fromBase },
    TreeObject: { from: fromBase },
    ObjectReference: { from: function (f) { return f || null; } },
    Game: { getFormEx: function () { return null; } },
  };
  const stubs = {
    skyrimPlatform: sp,
    '../sync/movement': {},
    // Thornswood #9062. The locks are test-lock-sync.js's.
    '../view/serverLocks': { ServerLocks: { notePlaced: function () { }, latched: function () { return false; } } },
    '../features/paidUnlocks': { hasPaidUnlock: () => true },
    './formTypeEx': {
      FormTypeEx: {
        isItem: function (t) {
          return [T.Ammo, T.Armor, T.Book, T.Ingredient, T.Light, T.Potion, T.ScrollItem, T.SoulGem, T.Weapon, T.Misc, T.Key].indexOf(t) >= 0;
        },
      },
    },
  };
  w.ObjectReferenceEx = load(OBJECTREFERENCEEX, stubs).ObjectReferenceEx;
  return w;
}

function run(what, fn) {
  try { fn(); } catch (e) { fail++; console.log('FAIL  ' + what + ': ' + (e && e.stack || e)); }
}

run('a cell that finishes loading', function () {
  const w = rig();
  w.add('chest', 0x00020570, T.Container);
  w.add('bench', 0x000727a6, T.Furniture);
  w.add('plate', 0x000ab000, T.Misc);
  w.add('potion', 0x000ab001, T.Potion);
  w.add('key', 0x000ab002, T.Key);
  w.add('torch', 0x000671a8, T.Light);
  w.add('flower', 0x0100122a, T.Flora, { ingredient: { id: 0x77e1e } });
  w.add('herb tree', 0x000ab003, T.Tree, { ingredient: { id: 0x5 } });
  w.add('locked chest', 0x000ab004, T.Container, { locked: true });
  w.add('lever', 0x000ab005, T.Activator);
  w.add('door', 0x00017762, T.Door);
  w.add('locked door', 0x00017763, T.Door, { locked: true });
  w.add('scripted secret door', 0x00017764, T.Door, { baseId: 0x6f703 });
  w.add('bare bush', 0x000ab006, T.Flora);
  w.add('bare tree', 0x000ab007, T.Tree);
  w.add('disabled crate', 0x000ab008, T.Container, { disabled: true });
  w.add('dropped plate', 0xff000123, T.Misc);
  w.add('trader', 0x000198b1, T.NPC);

  w.ObjectReferenceEx.dealWithPlacedRefs(w.cell);

  for (const name of ['chest', 'bench', 'plate', 'potion', 'key', 'torch', 'flower', 'herb tree']) {
    yes('the placed ' + name + ' is blocked, so a press goes to the server', w.blocked.get(name) === true);
  }
  yes('a locked chest is dealt with and left to Skyrim until it opens, as before', w.blocked.get('locked chest') === false);
  yes('a lever is dealt with and left to Skyrim, as before', w.blocked.get('lever') === false);
  yes('a placed door is blocked before its server view arrives', w.blocked.get('door') === true);
  yes('a locked door is left to Skyrim until it opens', w.blocked.get('locked door') === false);
  yes('the scripted secret door keeps its local activation', w.blocked.get('scripted secret door') === false);
  yes('a bush with nothing to pick is left alone (the server does not hold it)', !w.blocked.has('bare bush'));
  yes('a tree with nothing to pick is left alone (the server does not hold it)', !w.blocked.has('bare tree'));
  yes('a disabled reference is left alone (the server does not hold an initially disabled one)', !w.blocked.has('disabled crate'));
  yes('a reference the server made is left to its own message', !w.blocked.has('dropped plate'));
  yes('a person or NPC is left alone', !w.blocked.has('trader'));
});

run('remoteServer.ts deals with every cell that finishes loading', function () {
  const src = fs.readFileSync(REMOTESERVER, 'utf8');
  yes('it calls dealWithPlacedRefs on cellFullyLoaded',
    /controller\.on\(\s*["']cellFullyLoaded["'][\s\S]{0,200}ObjectReferenceEx\.dealWithPlacedRefs\(e\.cell\)/.test(src));
});

console.log((fail ? 'FAIL' : 'PASS') + '  test-placed-refs-on-cell-load: ' + pass + ' passed, ' + fail + ' failed');
process.exit(fail ? 1 : 0);
