'use strict';
// test-10755-main-menu-views.js
//
//     node skymp5-client/test-10755-main-menu-views.js
//
// Thornswood #10755: nobody is drawn at the main menu.
//
// The cause: changing character goes out to the main menu, and the model
// keeps the people of the world you left until the next connection. The views
// went on being updated from it, and the game has nowhere to put anybody
// there: placeAtMe handed nothing back and every frame's update threw.
//
// WHAT THIS RUNS. The real worldView.ts and formViewArray.ts over a stand-in
// FormView whose update throws while there is no world, as the game's does.
const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const ts = require('typescript');

function load(file, stubs) {
  const js = ts.transpileModule(fs.readFileSync(path.join(__dirname, 'src', file), 'utf8'), {
    compilerOptions: { target: ts.ScriptTarget.ES2020, module: ts.ModuleKind.CommonJS },
  }).outputText;
  const exports = {};
  new Function('require', 'exports', js)(name => stubs[name] || {}, exports);
  return exports;
}

function rig() {
  const w = { world: 0x3c, made: 0, gone: 0, model: { playerCharacterFormIdx: 0, playerCharacterRefrId: 0x14,
    forms: [{ refrId: 0x14 }, { refrId: 0x100084463 }, { refrId: 0xff000102, appearance: { name: 'Astrid' } }] } };
  class FormView {
    constructor(id) { this.id = id; w.made++; }
    getRemoteRefrId() { return this.id; }
    wants() { return true; }
    update() { if (!w.world) { throw new Error("Cannot read properties of null (reading 'getFormID')"); } this.drawn = true; }
    destroy() { w.gone++; }
  }
  FormView.isDisplayingNicknames = false;
  const service = { setFormViewArray() { }, setI() { } };
  const { FormViewArray } = load('view/formViewArray.ts', {
    './formView': { FormView },
    '../services/spApiInteractor': { SpApiInteractor: { getControllerInstance: () => ({ lookupListener: () => service }) } },
  });
  const { WorldView } = load('view/worldView.ts', {
    skyrimPlatform: { Menu: { Main: 'Main Menu', Map: 'MapMenu' } },
    './formView': { FormView },
    './formViewArray': { FormViewArray },
    './ownNameTag': { OwnNameTag: class { update() { } remove() { } } },
    './playerCharacterDataHolder': { PlayerCharacterDataHolder: { updateData() { } } },
    '../services/services/clientListener': { ClientListener: class { } },
    '../logging': { logTrace() { } },
  });
  const handlers = {};
  w.fire = (name, e) => (handlers[name] || []).forEach(f => f(e));
  const player = { getWorldSpace: () => (w.world ? { getFormID: () => w.world } : null), getParentCell: () => null };
  w.view = new WorldView({ storage: {}, settings: { 'skymp5-client': {} }, Game: { getPlayer: () => player }, Ui: { isMenuOpen: () => false } }, {
    on: (name, f) => { (handlers[name] = handlers[name] || []).push(f); }, once() { },
    lookupListener: () => ({ isSinglePlayer: false, getWorldModel: () => w.model }),
  });
  w.view.setFormViewUpdateAllowed(true);
  w.frames = n => { for (let i = 0; i < n; i++) { w.fire('update'); } };
  return w;
}

let passed = 0, failed = 0;
function test(name, run) {
  try { run(); passed++; console.log('PASS  ' + name); }
  catch (e) { failed++; console.log('FAIL  ' + name + ': ' + (e && e.message)); }
}

test('in the world everybody but you is drawn', () => {
  const w = rig(); w.frames(3);
  assert.equal(w.made, 2); assert.equal(w.gone, 0);
});

test('at the main menu their views end, and no frame tries them again', () => {
  const w = rig(); w.frames(3);
  w.world = 0; w.fire('menuOpen', { name: 'Main Menu' }); w.frames(250);
  assert.equal(w.made, 2); assert.equal(w.gone, 2);
});

test('back in the world, the same one too, they are drawn afresh', () => {
  const w = rig(); w.frames(3);
  w.world = 0; w.fire('menuOpen', { name: 'Main Menu' }); w.frames(5);
  w.world = 0x3c; w.fire('menuClose', { name: 'Main Menu' }); w.frames(3);
  assert.equal(w.made, 4); assert.equal(w.gone, 2);
});

test('the map takes nobody away', () => {
  const w = rig(); w.frames(3);
  w.fire('menuOpen', { name: 'MapMenu' }); w.frames(3);
  assert.equal(w.gone, 0);
});

console.log(passed + ' passed, ' + failed + ' failed');
process.exitCode = failed ? 1 : 0;
