// test-8987-race-menu-people.js
//
//     node skymp5-client/test-8987-race-menu-people.js
//
// Thornswood #8987, the 13 Dec Main playtest: "trying to make a new
// character, this [person] showed up to make out with me". Every new
// character stands on the creation hall's one marker, and the server log has
// both of that hour's new characters on it at once (3756,-496 in
// 19bad4:Skyrim Unbound.esp), so the other one stood in the race menu's
// camera with their hair filling the screen over the race list.
//
// The fix: while this game's RaceSex Menu is open, WorldView passes
// peopleHidden to FormViewArray.updateAll, and every other person (a form
// with an appearance) is not drawn; the first frame after the menu shuts
// draws them again. NPCs and objects are drawn as before, so an NPC this
// game hosts is kept through a face change in the world.
//
// WHAT THIS RUNS. The real formViewArray.ts with its TypeScript types taken
// off, over a stand-in FormView that counts what is made and taken down, and
// it reads worldView.ts for the menu it asks about. Run it against the code
// before the change with FORMVIEWARRAY=<that file> and WORLDVIEW=<that file>:
// the people are still drawn there.
'use strict';

const fs = require('fs');
const path = require('path');

const ROOT = __dirname;
const FORMVIEWARRAY = process.env.FORMVIEWARRAY || path.join(ROOT, 'src', 'view', 'formViewArray.ts');
const WORLDVIEW = process.env.WORLDVIEW || path.join(ROOT, 'src', 'view', 'worldView.ts');

let pass = 0, fail = 0;
function yes(what, cond) {
  if (cond) { pass++; console.log('PASS  ' + what); }
  else { fail++; console.log('FAIL  ' + what); }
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

// ------------------------------------------------------------------ rig --
const made = [], gone = [];
function FormView(refrId) { this.refrId = refrId; made.push(refrId); }
FormView.prototype.update = function () { };
FormView.prototype.destroy = function () { gone.push(this.refrId); };
FormView.prototype.getRemoteRefrId = function () { return this.refrId; };
FormView.prototype.wants = function () { return true; };
FormView.prototype.drawEachFrame = function () { };
function GamemodeUpdateService() { }
const gamemode = { setFormViewArray: function () { }, setI: function () { } };
const stubs = {
  './formView': { FormView: FormView },
  '../services/spApiInteractor': {
    SpApiInteractor: { getControllerInstance: function () { return { lookupListener: function () { return gamemode; } }; } },
  },
  '../services/services/gamemodeUpdateService': { GamemodeUpdateService: GamemodeUpdateService },
};
const FormViewArray = load(FORMVIEWARRAY, stubs).FormViewArray;

const ME = 0xff000060, OTHER = 0xff000061, NPC = 0xff000500, DOOR = 0x0001a6e4;
const face = { raceId: 0x13746, name: 'made' };
const world = {
  forms: [
    { refrId: ME, appearance: face, movement: { pos: [0, 0, 0] } },
    { refrId: OTHER, appearance: face, movement: { pos: [0, 0, 0] } },
    { refrId: NPC, baseId: 0x13bbd, movement: { pos: [300, 0, 0] } },
    { refrId: DOOR, baseId: 0x31897 },
  ],
  playerCharacterFormIdx: 0,
  playerCharacterRefrId: ME,
};
const views = new FormViewArray();
function frame(menuOpen) {
  views.resize(world.forms.length);
  views.updateAll(world, false, false, menuOpen);
}
function drawn(id) {
  for (let i = 0; i < views.getFormViewsArrayLength(); i++) {
    const v = views.getNthFormView(i);
    if (v && v.getRemoteRefrId() === id) { return true; }
  }
  return false;
}

// ---------------------------------------------------------------- runs --
frame(false);
yes('A1 with no race menu up, the other person, the NPC and the door are drawn',
  drawn(OTHER) && drawn(NPC) && drawn(DOOR));
yes('A1 and this game\'s own character has no view of its own here (show-me off)', !drawn(ME));

frame(true);
yes('A2 the race menu opens: the other person is not drawn (the Done when)', !drawn(OTHER));
yes('A2 and their view was taken down once', gone.filter(function (id) { return id === OTHER; }).length === 1);
yes('A2 the NPC and the door stay drawn, so hosting and the room are kept', drawn(NPC) && drawn(DOOR));

for (let i = 0; i < 30; i++) { frame(true); }
yes('A3 a second of frames with the menu up: still not drawn, and not made again',
  !drawn(OTHER) && made.filter(function (id) { return id === OTHER; }).length === 1);

frame(false);
yes('A4 the menu shuts: the other person is drawn again on the next frame',
  drawn(OTHER) && made.filter(function (id) { return id === OTHER; }).length === 2);

const wv = fs.readFileSync(WORLDVIEW, 'utf8');
yes('A5 WorldView asks whether this game\'s RaceSex Menu is open and passes it to both view arrays',
  /isMenuOpen\(\s*['"]RaceSex Menu['"]\s*\)/.test(wv) &&
  /formViews\.updateAll\([^)]*peopleHidden\)/.test(wv) &&
  /cloneFormViews\.updateAll\([^)]*peopleHidden\)/.test(wv));

console.log('\n' + pass + ' passed, ' + fail + ' failed');
process.exitCode = fail ? 1 : 0;
