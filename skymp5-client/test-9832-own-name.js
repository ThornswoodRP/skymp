'use strict';
// test-9832-own-name.js
//
//     node skymp5-client/test-9832-own-name.js
//
// Thornswood #9832: your own name over your own head in third person.
//
// The cause: a name was drawn only by a FormView, and FormViewArray makes
// none for this game's own character, so nobody saw their own name.
//
// WHAT THIS RUNS. The real worldView.ts, ownNameTag.ts and nameTag.ts over a
// stand-in game that keeps the texts on the screen and refuses to move, size
// or destroy one that is gone. formViewArray.ts is not run: other people's
// names are test-name-view-identity.js's.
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

const THIRD = 9;
const ME = 0xff000101;

function rig() {
  delete globalThis.__thornswoodOwnName;
  delete globalThis.__thornswoodOwnNameText;
  const w = {
    texts: new Map(), camera: THIRD, sneaking: false, loaded: true, hood: false,
    menus: new Set(), head: [0.5, 0.75, 1], heads: [], idTextNickname: {},
    model: { forms: [undefined, { refrId: ME, appearance: { name: 'Astrid' } }], playerCharacterFormIdx: 1, playerCharacterRefrId: ME },
  };
  const live = id => { assert(w.texts.has(id), 'only a text on the screen is touched'); return w.texts.get(id); };
  let nextId = 0;
  const player = {
    getWorldSpace: () => ({ getFormID: () => 0x3c }), getParentCell: () => null,
    is3DLoaded: () => w.loaded, isSneaking: () => w.sneaking, wornHasKeyword: () => w.hood,
  };
  const skyrimPlatform = {
    Actor: { from: refr => refr },
    Game: { getPlayer: () => player, getCameraState: () => w.camera },
    Keyword: { getKeyword: () => ({}) },
    Menu: { Main: 'Main Menu', Loading: 'Loading Menu', Map: 'MapMenu' },
    NetImmerse: { getNodeWorldPositionX: () => 10, getNodeWorldPositionY: () => 20, getNodeWorldPositionZ: () => 100 },
    Utility: { getINIInt: key => (/W:/.test(key) ? 1920 : 1080) },
    worldPointToScreenPoint: p => { w.heads.push(p); return [w.head]; },
    createText(x, y, name, colour) { const id = ++nextId; w.texts.set(id, { x, y, name, colour }); return id; },
    destroyText(id) { live(id); w.texts.delete(id); },
    setTextPos(id, x, y) { Object.assign(live(id), { x, y }); },
    setTextSize(id, size) { live(id).size = size; },
    setTextString(id, name) { live(id).name = name; },
  };
  const stubs = { skyrimPlatform };
  stubs['./screenResolution'] = load('view/screenResolution.ts', stubs);
  stubs['./nameTag'] = load('view/nameTag.ts', stubs);
  stubs['./ownNameTag'] = load('view/ownNameTag.ts', stubs);
  w.FormView = { isDisplayingNicknames: true };
  const { WorldView } = load('view/worldView.ts', Object.assign({
    './formView': { FormView: w.FormView },
    './formViewArray': { FormViewArray: class { resize() { } updateAll() { } } },
    './playerCharacterDataHolder': { PlayerCharacterDataHolder: { updateData() { } } },
    '../services/services/clientListener': { ClientListener: class { } },
    '../logging': { logTrace() { } },
  }, stubs));
  const handlers = {};
  const controller = {
    on: (name, f) => { (handlers[name] = handlers[name] || []).push(f); },
    once() { },
    lookupListener: () => ({ isSinglePlayer: false, getWorldModel: () => w.model }),
  };
  w.fire = (name, e) => (handlers[name] || []).forEach(f => f(e));
  w.open = name => { w.menus.add(name); w.fire('menuOpen', { name }); };
  w.close = name => { w.menus.delete(name); w.fire('menuClose', { name }); };
  w.view = new WorldView({
    storage: {}, settings: { 'skymp5-client': {} },
    Game: skyrimPlatform.Game, Ui: { isMenuOpen: name => w.menus.has(name) },
  }, controller);
  w.view.setFormViewUpdateAllowed(true);
  w.frame = () => { w.fire('update'); return Array.from(w.texts.values()); };
  return w;
}

let passed = 0, failed = 0;
function test(name, run) {
  try { run(); passed++; console.log('PASS  ' + name); }
  catch (e) { failed++; console.log('FAIL  ' + name + ': ' + (e && e.message)); }
}

test('in third person your own name is over your own head, once', () => {
  const w = rig();
  w.frame(); const [text, ...more] = w.frame();
  assert.equal(more.length, 0);
  assert.equal(text.name, 'Astrid');
  assert.deepEqual([text.x, text.y, text.size], [960, 270, 0.5]);
  assert.deepEqual(text.colour, [1, 1, 1, 0.8], 'the ink other names are drawn in');
  assert.deepEqual(w.heads[0], [10, 20, 132], 'as far over the head as other names');
});

// thornswood-front.js draws your character's number under the text this names,
// so with no id there is no number (Thornswood #10240).
test('the front is told which text your name is, for as long as it is drawn', () => {
  const w = rig();
  const told = () => globalThis.__thornswoodOwnNameText;
  assert.equal(told(), undefined);
  w.frame();
  const [first] = w.texts.keys();
  assert.equal(told(), first);
  w.frame(); assert.equal(told(), first);
  w.sneaking = true; w.frame(); assert.equal(told(), undefined);
  w.sneaking = false; w.frame();
  const [second] = w.texts.keys();
  assert.notEqual(second, first);
  assert.equal(told(), second);
  w.open('Main Menu'); assert.equal(told(), undefined);
  assert.deepEqual(w.idTextNickname, {}, 'and it is not among other people\'s names');
});

test('it moves with your head and is the same text', () => {
  const w = rig(); w.frame();
  const [id] = w.texts.keys();
  w.head = [0.25, 0.5, 1];
  const [text] = w.frame();
  assert.deepEqual([text.x, text.y], [480, 540]);
  assert.deepEqual(Array.from(w.texts.keys()), [id]);
});

test('it shows from every camera that looks at you, and from no other', () => {
  const w = rig();
  const shown = [];
  for (let state = 0; state <= 12; state++) { w.camera = state; if (w.frame().length) { shown.push(state); } }
  assert.deepEqual(shown, [1, 5, 8, 9, 10, 11, 12]);
});

for (const [why, hide, show] of [
  ['you sneak', w => { w.sneaking = true; }, w => { w.sneaking = false; }],
  ['your outfit hides who you are', w => { w.hood = true; }, w => { w.hood = false; }],
  ['your body is not loaded', w => { w.loaded = false; }, w => { w.loaded = true; }],
  ['F1 has taken every name down', w => { w.FormView.isDisplayingNicknames = false; }, w => { w.FormView.isDisplayingNicknames = true; }],
  ['the front says so (Settings, or a window open)', () => { globalThis.__thornswoodOwnName = false; }, () => { globalThis.__thornswoodOwnName = true; }],
  ['your head is behind the camera', w => { w.head = [0.5, 0.5, -1]; }, w => { w.head = [0.5, 0.5, 1]; }],
  ['you change your face', w => w.open('RaceSex Menu'), w => w.close('RaceSex Menu')],
  ['the map is open', w => w.open('MapMenu'), w => w.close('MapMenu')],
  ['you have no character', w => { w.model.playerCharacterFormIdx = -1; }, w => { w.model.playerCharacterFormIdx = 1; }],
]) {
  test('it goes while ' + why + ', and comes back', () => {
    const w = rig();
    assert.equal(w.frame().length, 1);
    hide(w); assert.equal(w.frame().length, 0);
    show(w); assert.equal(w.frame()[0].name, 'Astrid');
  });
}

// The Loading Menu is not here: a plugin hears of it only after the load, so
// the engine draws no text in one (misc/tests/node/test_loading_screen_native).
test('it goes as the Main Menu opens, with no frame after it', () => {
  const w = rig(); w.frame();
  w.open('Main Menu');
  assert.equal(w.texts.size, 0);
  assert.equal(w.frame().length, 0);
  w.close('Main Menu');
  assert.equal(w.frame().length, 1);
});

test('a new name, and another character, are written over the old one', () => {
  const w = rig(); w.frame();
  w.model.forms[1].appearance = { name: 'Astrid the Red' };
  assert.deepEqual(w.frame().map(t => t.name), ['Astrid the Red']);
  w.model = { forms: [{ refrId: ME + 1, appearance: { name: 'Bjorn' } }], playerCharacterFormIdx: 0 };
  assert.deepEqual(w.frame().map(t => t.name), ['Bjorn']);
});

test('a character with no name yet has nothing over the head', () => {
  const w = rig();
  w.model.forms[1].appearance = { name: '' };
  assert.equal(w.frame().length, 0);
  w.model.forms[1].appearance = undefined;
  assert.equal(w.frame().length, 0);
});

test('destroying the view takes it down', () => {
  const w = rig(); w.frame(); w.view.destroy();
  assert.equal(w.texts.size, 0);
});

test('a world that must not be drawn yet has no name either', () => {
  const w = rig(); w.view.setFormViewUpdateAllowed(false);
  assert.equal(w.frame().length, 0);
});

console.log(passed + ' passed, ' + failed + ' failed');
process.exit(failed ? 1 : 0);
