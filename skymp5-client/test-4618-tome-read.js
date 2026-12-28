// test-4618-tome-read.js
//
//     node skymp5-client/test-4618-tome-read.js
//
// Thornswood #4618. A spell tome that is read is asked about once, by the
// message a read always sent, whether or not the game still reports an equip
// for it. When the game's reads could not be hooked, the equip is the report,
// as before. Everything else that is equipped is reported as before.
//
// WHAT THIS RUNS. The real sendInputsService.ts with its types stripped, over
// stand-ins for the client's modules and the game.
'use strict';

const fs = require('fs');
const path = require('path');
const FILE = path.join(__dirname, 'src', 'services', 'services', 'sendInputsService.ts');

let failed = 0;
function same(what, got, want) {
  const ok = JSON.stringify(got) === JSON.stringify(want);
  if (!ok) { failed++; }
  console.log((ok ? 'PASS  ' : 'FAIL  ') + what + (ok ? '' : ': got ' + JSON.stringify(got)));
}

function toJs(src) {
  const ts = require('typescript');
  return ts.transpileModule(src, { compilerOptions: { target: ts.ScriptTarget.ES2019, module: ts.ModuleKind.CommonJS } }).outputText;
}

const BOOK = 27, POTION = 46;
const TOME = 0x9cd51, NOVEL = 0x1afd9, ALE = 0x34c5e;
const form = (id, type, spell) => ({ getFormID: () => id, getType: () => type, getSpell: () => spell || null });
const tome = form(TOME, BOOK, {}), novel = form(NOVEL, BOOK), ale = form(ALE, POTION);
const stubs = {
  './clientListener': { ClientListener: class { } },
  '../../messages': { MsgType: { OnEquip: 11 } },
  skyrimPlatform: { FormType: { Book: BOOK, Potion: POTION, Ingredient: 30 }, Potion: { from: () => null }, Book: { from: (f) => (f.getType() === BOOK ? f : null) } },
};
const js = toJs(fs.readFileSync(FILE, 'utf8'));

// A game whose reads the platform hooked, or could not.
function game(hooked) {
  const handlers = {}, sent = [], calls = [];
  const exports = {};
  new Function('exports', 'require', js)(exports, (name) => stubs[name] || new Proxy({}, { get: () => class { } }));
  const service = new exports.SendInputsService(
    { storage: {}, setTomeReadsAsked: (asked) => { calls.push(asked); return hooked; } },
    { on: (name, fn) => { handlers[name] = fn; }, emitter: { on() { }, emit: (name, data) => { sent.push([name, data]); } } });
  const equip = (baseObj, actor) => handlers.equip({ actor: { getFormID: () => actor || 0x14 }, baseObj });
  return { service, handlers, sent, calls, equip };
}
const report = (baseId) => ['sendMessage', { message: { t: 11, baseId }, reliability: 'reliable' }];

let g = game(true);
same('1. the game is told to ask about tomes', g.calls, [true]);
if (g.handlers.tomeRead) { g.handlers.tomeRead({ bookId: TOME }); }
same('2. a tome read is one request, sent reliably', g.sent, [report(TOME)]);
g.equip(tome);
same('3. an equip the game reports for it too is not a second one', g.sent, [report(TOME)]);
g.equip(novel); g.equip(ale);
same('4. a book that teaches no spell, and a drink, are reported as before', g.sent.slice(1), [report(NOVEL), report(ALE)]);
g.equip(ale, 0xff000900);
same('5. and nobody else\'s', g.sent.length, 3);

g = game(false);
g.equip(tome);
same('6. when the reads could not be hooked, the equip is the report', g.sent, [report(TOME)]);

console.log(failed ? failed + ' failed' : 'all passed');
process.exit(failed ? 1 : 0);
