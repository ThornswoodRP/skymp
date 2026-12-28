// test-10534-frozen.js
//
//     node skymp5-client/test-10534-frozen.js
//
// Thornswood #10534. The server says when a spell freezes somebody and when
// they are free ("isFrozen"). A person's own game stops them, and an NPC's
// copy stops in every game near it.
//
// WHAT THIS RUNS. The real frozenService.ts, and the real applyFrozen of
// formView.ts, their types taken off, over a stand-in game.
//
// What it checks:
//   1. a freeze stops the swing, the spell and the steps once, however many
//      frames it lasts, and its end lets go once;
//   2. a reload of the script (storage kept) neither freezes nor frees twice,
//      and a loaded save starts free;
//   3. somebody who fell while frozen stays held by the death;
//   4. somebody rooted (isRooted) takes no step, and only that, also when a
//      freeze comes and goes meanwhile;
//   5. an NPC's copy is told once, a new copy again, and a person's copy and
//      a thing that is no actor are left alone.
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

const js = stripTypes(read('services', 'services', 'frozenService.ts'))
  .replace(/^import .*$/gm, '').replace('export class', 'class') + '\nreturn FrozenService;';
const FrozenService = new Function('ClientListener', 'RemoteServer', js)(class { }, function () { });

const calls = [];
const player = {
  interruptCast: function () { calls.push('no spell'); },
  setActorValue: function (n, v) { calls.push(n + ' ' + v); },
  setDontMove: function (b) { calls.push(b ? 'held' : 'let go'); },
};
const world = { forms: [], playerCharacterFormIdx: 0 };
const sp = {
  storage: {},
  Game: { getPlayer: function () { return player; } },
  Debug: { sendAnimationEvent: function (who, name) { calls.push(name); } },
};
let on = {};
function start() {
  on = {};
  return new FrozenService(sp, {
    on: function (name, f) { on[name] = f; },
    lookupListener: function () { return { getWorldModel: function () { return world; } }; },
  });
}
function took() { return calls.splice(0).join(', '); }
const FREEZE = 'no spell, attackStop, Paralysis 1, held';

start();
on.update();
world.forms[0] = {};
on.update();
yes('nobody froze: nothing is done', took() === '');
world.forms[0].isFrozen = true;
on.update(); on.update(); on.update();
yes('a freeze stops them once', took() === FREEZE);
start();
on.update();
yes('a reload of the script does not freeze twice', took() === '');
world.forms[0].isFrozen = false;
on.update(); on.update();
yes('its end lets them go once', took() === 'Paralysis 0, let go');

world.forms[0].isFrozen = true;
on.update(); took();
on.loadGame();
world.forms[0] = {};
on.update();
yes('a loaded save starts free', took() === '');

world.forms[0] = { isFrozen: true };
on.update(); took();
world.forms[0] = { isFrozen: false, isDead: true };
on.update();
yes('somebody who fell stays held by the death', took() === 'Paralysis 0');
// Thornswood #10588. Rooted, no step and nothing else.
start();
on.loadGame();
world.forms[0] = { isRooted: true };
on.update(); on.update();
yes('somebody rooted takes no step and may go on striking', took() === 'held');
world.forms[0].isFrozen = true;
on.update();
yes('frozen on top of it, they are stopped', took() === 'no spell, attackStop, Paralysis 1');
world.forms[0].isFrozen = false;
on.update();
yes('and stay rooted when the freeze ends', took() === 'Paralysis 0');
world.forms[0].isRooted = false;
on.update();
yes('until that ends too', took() === 'let go');
yes('the client starts the service', /new FrozenService\(sp, controller\)/.test(read('index.ts')));

const src = read('view', 'formView.ts');
const a = src.indexOf('  private applyFrozen(');
const View = new Function('Actor', stripTypes('class X {\n' + src.slice(a, src.indexOf('\n  }', a) + 4) + '\n}\n') + '\nreturn X;')({
  from: function (r) { return r.actor ? player : null; },
});
const view = new View();
view.refrId = 5; view.frozenOn = 0;
const copy = { actor: true };
view.applyFrozen(copy, false);
yes('a free NPC is told nothing', took() === '');
view.applyFrozen(copy, true); view.applyFrozen(copy, true);
yes('a frozen one is told once', took() === 'Paralysis 1');
view.refrId = 6;
view.applyFrozen(copy, true);
yes('and its new copy as well', took() === 'Paralysis 1');
view.applyFrozen(copy, false); view.applyFrozen(copy, false);
yes('and is let go once', took() === 'Paralysis 0');
view.applyFrozen({}, true);
yes('a thing that is no actor is left alone', took() === '' && view.frozenOn === 0);
yes('a person\'s copy is left to their own game',
  /this\.applyFrozen\(refr, model\.isFrozen === true && !model\.appearance\)/.test(src));

console.log('\n' + pass + ' passed, ' + fail + ' failed');
process.exit(fail ? 1 : 0);
