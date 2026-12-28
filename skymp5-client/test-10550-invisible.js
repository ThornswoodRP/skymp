// test-10550-invisible.js
//
//     node skymp5-client/test-10550-invisible.js
//
// Thornswood #10550. The server says who is invisible ("isInvisible").
//
// WHAT THIS RUNS. The real invisible.ts, invisibleService.ts and the real
// applyInvisible of formView.ts, their types taken off, over a stand-in game.
//
// What it checks:
//   1. one's own character has the shimmer as long as the server says, once,
//      over a reload of the script too, and a loaded save starts seen;
//   2. somebody else is a shimmer within three metres, nothing further off,
//      and whole again when it ends, each told once;
//   3. a body drawn anew is hidden anew, and nothing is done before it is
//      drawn;
//   4. a view that lets its reference go leaves it seen;
//   5. their name is not drawn over their head, and how far off they are is
//      looked at every frame.
'use strict';

const fs = require('fs');
const path = require('path');
const mod = require('module');
const SRC = path.join(__dirname, 'src');

let pass = 0;
let fail = 0;
function yes(what, cond) {
  if (cond) { pass++; console.log('PASS  ' + what); }
  else { fail++; console.log('FAIL  ' + what); }
}
function stripTypes(src) {
  if (typeof mod.stripTypeScriptTypes === 'function') {
    const warn = process.emitWarning;
    process.emitWarning = function () { };
    try { return mod.stripTypeScriptTypes(src, { mode: 'transform' }); }
    finally { process.emitWarning = warn; }
  }
  const ts = require('typescript');
  return ts.transpileModule(src, {
    compilerOptions: { target: ts.ScriptTarget.ES2019, module: ts.ModuleKind.ESNext },
  }).outputText;
}
const read = function () {
  return fs.readFileSync(path.join.apply(path, [SRC].concat([].slice.call(arguments))), 'utf8').split('\r').join('');
};
const plain = function (src) { return stripTypes(src).replace(/^import .*$/gm, '').replace(/^export /gm, ''); };

const calls = [];
function took() { return calls.splice(0).join(', '); }
function body() {
  return {
    actor: true, drawn: true, far: 0,
    addSpell: function (s) { calls.push('shimmer ' + s.id.toString(16)); },
    removeSpell: function (s) { calls.push('no shimmer ' + s.id.toString(16)); },
    setAlpha: function (a, fade) { calls.push('alpha ' + a + (fade ? ' fading' : '')); },
    is3DLoaded: function () { return this.drawn; },
    getDistance: function (other) { return other.far; },
  };
}
const me = body();
const Game = { getPlayer: function () { return me; }, getFormEx: function (id) { return { id: id }; } };
const Spell = { from: function (f) { return f; } };
const Actor = { from: function (r) { return r && r.actor ? r : null; } };
const look = new Function('Game', 'Spell', plain(read('view', 'invisible.ts')) + '\nreturn { setShimmer, kShimmerWithin };')(Game, Spell);

// ---- one's own character
const world = { forms: [], playerCharacterFormIdx: 0 };
const sp = { storage: {}, Game: Game };
let on = {};
const Service = new Function('ClientListener', 'RemoteServer', 'setShimmer',
  plain(read('services', 'services', 'invisibleService.ts')) + '\nreturn InvisibleService;')(class { }, function () { }, look.setShimmer);
function start() {
  on = {};
  return new Service(sp, {
    on: function (name, f) { on[name] = f; },
    lookupListener: function () { return { getWorldModel: function () { return world; } }; },
  });
}
start();
on.update();
world.forms[0] = {};
on.update();
yes('nobody is invisible: nothing is done', took() === '');
world.forms[0].isInvisible = true;
on.update(); on.update();
yes('one\'s own character shimmers, told once', took() === 'shimmer d61e3');
start();
on.update();
yes('a reload of the script does not tell it twice', took() === '');
world.forms[0].isInvisible = false;
on.update(); on.update();
yes('and is whole again once', took() === 'no shimmer d61e3');
world.forms[0].isInvisible = true;
on.update(); took();
on.loadGame();
world.forms[0] = {};
on.update();
yes('a loaded save starts seen', took() === '');
yes('the client starts the service', /new InvisibleService\(sp, controller\)/.test(read('index.ts')));

// ---- somebody else
const src = read('view', 'formView.ts');
const a = src.indexOf('  private applyInvisible(');
const View = new Function('Actor', 'Game', 'setShimmer', 'kShimmerWithin',
  stripTypes('class X {\n' + src.slice(a, src.indexOf('\n  }', a) + 4) + '\n}\n') + '\nreturn X;')(
  Actor, Game, look.setShimmer, look.kShimmerWithin);
function newView() {
  const v = new View();
  v.refrId = 5; v.unseenOn = 0; v.unseenGone = undefined;
  return v;
}
let view = newView();
let them = body();
them.far = 1000;
view.applyInvisible(them, false);
yes('somebody seen is left alone', took() === '');
view.applyInvisible(them, true); view.applyInvisible(them, true);
yes('far off they are gone at once, told once', took() === 'shimmer d61e3, alpha 0');
them.far = 200;
view.applyInvisible(them, true); view.applyInvisible(them, true);
yes('within three metres they fade in as a shimmer', took() === 'alpha 1 fading');
them.far = 220;
view.applyInvisible(them, true);
yes('and out again past it', took() === 'alpha 0 fading');
them.drawn = false;
view.applyInvisible(them, true);
yes('a body not drawn is told nothing', took() === '');
them.drawn = true;
view.applyInvisible(them, true);
yes('drawn anew it is hidden anew, at once', took() === 'shimmer d61e3, alpha 0');
view.applyInvisible(them, false); view.applyInvisible(them, false);
yes('at its end they are whole, told once', took() === 'no shimmer d61e3, alpha 1');
view.applyInvisible(them, true); took();
view.refrId = 6;
view.applyInvisible(them, true);
yes('a new copy of them is hidden as well', took() === 'shimmer d61e3, alpha 0');
view.applyInvisible({}, true);
yes('a thing that is no actor is left alone', took() === '');

// ---- the rest of the view
const b = src.indexOf('    const unseenId = this.unseenOn;');
const letGo = new Function('once', 'Actor', 'Game', 'setShimmer',
  stripTypes('function f() {\n' + src.slice(b, src.indexOf('    const adoptedId', b)) + '\n}') + '\nreturn f;');
let next = null;
const kept = body();
const go = letGo(function (e, f) { next = f; }, Actor, { getFormEx: function () { return kept; } },
  function (actor, yesno) { calls.push(yesno ? 'shimmer' : 'no shimmer'); });
view = newView(); view.unseenOn = 5;
go.call(view); next();
yes('a view that goes leaves its reference seen', took() === 'no shimmer, alpha 1' && view.unseenOn === 0);
view.unseenOn = 5;
go.call(view); view.unseenOn = 5; next();
yes('unless it has taken it again by then', took() === '');
const each = src.slice(src.indexOf('  drawEachFrame('), src.indexOf('  private drawOverHead('));
yes('how far off they are is looked at every frame, an enemy\'s too',
  /\(!model\.appearance && !model\.isInvisible\)/.test(each) && /this\.applyInvisible\(refr, model\.isInvisible === true\)/.test(each));
yes('their name is not over their head', /const isVisibleByPlayer = [^;]*!model\.isInvisible/.test(src));

console.log('\n' + pass + ' passed, ' + fail + ' failed');
process.exit(fail ? 1 : 0);
