// test-10536-npc-hands.js
//
//     node skymp5-client/test-10536-npc-hands.js
//
// Thornswood #10536. A server NPC puts its dagger away to cast and takes it
// out again to strike. Its copy in this game changes only what is in its
// hands: until then every change of equipment took all its clothes off first.
//
// WHAT THIS RUNS. The real applyHands of sync/equipment.ts, its types taken
// off, over a stand-in actor that writes down what is done to it.
'use strict';

const fs = require('fs');
const path = require('path');

let failed = 0;
function same(what, got, want) {
  const ok = JSON.stringify(got) === JSON.stringify(want);
  if (!ok) { failed++; }
  console.log((ok ? 'PASS  ' : 'FAIL  ') + what + (ok ? '' : ': got ' + JSON.stringify(got)));
}
function toJs(src) {
  const mod = require('module');
  if (typeof mod.stripTypeScriptTypes === 'function') { return mod.stripTypeScriptTypes(src, { mode: 'transform' }); }
  const ts = require('typescript');
  return ts.transpileModule(src, { compilerOptions: { target: ts.ScriptTarget.ES2019, module: ts.ModuleKind.ESNext } }).outputText;
}

const DAGGER = 0x1397e, AXE = 0x13790, ROBE = 0x10d2b4, HOOD = 0x10d2b5, SPARKS = 0x2dd2a, WARD = 0x13018;
const kinds = { [DAGGER]: 'weapon', [AXE]: 'weapon', [SPARKS]: 'spell', [WARD]: 'spell' };
const from = (kind) => ({ from: (f) => (f && f.kind === kind ? f : null) });
const stubs = {
  Actor: from('actor'), Ammo: from('ammo'), Weapon: from('weapon'), Spell: from('spell'),
  Game: { getFormEx: (id) => ({ id, kind: kinds[id] || 'armour' }) }, Ui: {}, setInventory: () => { },
};
const js = toJs(fs.readFileSync(path.join(__dirname, 'src', 'sync', 'equipment.ts'), 'utf8').split('\r').join(''))
  .replace(/^import [\s\S]*?;$/gm, '').replace(/^export /gm, '') + '\nreturn applyHands;';
const applyHands = new Function(...Object.keys(stubs), js)(...Object.values(stubs));

const wear = (baseId, more) => Object.assign({ baseId, count: 1, worn: true }, more);
const eq = (entries, spells) => Object.assign({ inv: { entries }, numChanges: 1 }, spells);
const dressed = [wear(ROBE), wear(HOOD)];

// Whether the hands were enough, and what was done to the copy.
function change(was, now) {
  const done = [];
  let inHand = was || {};
  const ok = applyHands({
    removeItem: (f) => done.push('off ' + f.id.toString(16)),
    addItem: (f) => done.push('add ' + f.id.toString(16)),
    equipItemEx: (f, slot) => done.push('hold ' + f.id.toString(16) + ' ' + (slot === 2 ? 'left' : 'right')),
    equipSpell: (f, hand) => done.push('spell ' + f.id.toString(16) + ' ' + hand),
    getEquippedSpell: (hand) => ({ id: hand ? inHand.rightSpell : inHand.leftSpell }),
    unequipSpell: (f, hand) => done.push('no spell ' + hand),
  }, was, now);
  return [ok, done];
}

const armed = eq([...dressed, wear(DAGGER)]);
same('1. the dagger goes and the spell comes, the robe stays on',
  change(armed, eq(dressed, { rightSpell: SPARKS })), [true, ['off 1397e', 'spell 2dd2a 1']]);
same('2. and back again',
  change(eq(dressed, { rightSpell: SPARKS }), armed), [true, ['no spell 1', 'add 1397e', 'hold 1397e right']]);
same('3. another spell takes the first one\'s place',
  change(eq(dressed, { leftSpell: SPARKS }), eq(dressed, { leftSpell: WARD })), [true, ['spell 13018 0']]);
same('4. a new hood takes the whole outfit',
  change(armed, eq([wear(ROBE), wear(DAGGER)], { leftSpell: WARD })), [false, []]);
same('5. so does a tempered axe',
  change(eq(dressed), eq([...dressed, wear(AXE, { health: 1.2 })])), [false, []]);
same('6. so does the first outfit, and one sent again unchanged',
  [change(undefined, armed), change(armed, armed)], [[false, []], [false, []]]);

console.log(failed ? failed + ' failed' : 'all passed');
process.exit(failed ? 1 : 0);
