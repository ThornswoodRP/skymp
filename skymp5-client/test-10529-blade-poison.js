// test-10529-blade-poison.js
//
//     node skymp5-client/test-10529-blade-poison.js
//
// Thornswood #10529. A person puts a poison on their weapon in the game's own
// menu, and the server is told which poison is on which weapon.
//
// WHAT THIS RUNS. The real bladePoisonService.ts over the real getInventory and
// ownRemovals of inventory.ts, their types taken off, over a stand-in game
// whose pack is the extra lists the native hands out.
//
// What it checks:
//   1. a bottle that left the pack for nowhere, with that poison on a weapon in
//      the hand, is told once, with the hand;
//   2. a bottle the server's pack took away, one put in a chest or on the
//      ground, one drunk (no poison), and one with no weapon carrying it, are
//      not;
//   3. a brewed poison on a blade is read with what is in it, and an apply
//      builds its form before the blade that names it;
//   4. somebody else's copy carries no poison, this person's own blade does.
'use strict';

const fs = require('fs');
const path = require('path');
const mod = require('module');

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
function load(file, stubs) {
  let js = stripTypes(fs.readFileSync(path.join(__dirname, 'src', file), 'utf8').split('\r').join(''));
  js = js.replace(/^import\s+\{([^}]*)\}\s+from\s+["']([^"']+)["'];?/gm, function (m, names, from) {
    if (!stubs[from]) { throw new Error('no stand-in for ' + from); }
    const list = names.split(',').map(function (n) { return n.trim(); }).filter(Boolean);
    return 'const { ' + list.join(', ') + ' } = __stub(' + JSON.stringify(from) + ');';
  });
  const exported = [];
  js = js.replace(/^export\s+(class|const|let|var|function)\s+(\w+)/gm, function (m, kind, name) {
    exported.push(name);
    return kind + ' ' + name;
  });
  js += '\nreturn { ' + exported.join(', ') + ' };';
  return new Function('__stub', js)(function (from) { return stubs[from]; });
}

const DAGGER = 0x1397e;
const POISON = 0x3a5a4;
const POTION = 0x3eadd;
const BREWED = 0xff812345;
const BREW = { name: 'Weak Poison', poison: true,
  effects: [{ effectId: 0x3eb42, magnitude: 8, area: 0, duration: 0 }] };

function none() { return null; }
let changes = [];
const built = [];
const copies = {};
const player = {
  removeAllItems: function () { }, unequipAll: function () { },
  removeItem: function () { }, addItem: function () { }, getEquippedSpell: none,
  getFormID: function () { return 0x14; },
  getBaseObject: function () { return { getFormID: function () { return 7; } }; },
  isEquipped: function () { return false; },
};
function form(id) {
  return { getFormID: function () { return id; }, getType: function () { return 0; }, getName: function () { return ''; }, poison: id === POISON || id === BREWED };
}
const from = function (f) { return f || null; };
const game = {
  storage: {},
  Game: { getPlayer: function () { return player; }, getFormEx: form },
  Actor: { from: from }, ActorBase: { from: from }, ObjectReference: Object.assign(function () { }, { from: from }),
  Ammo: { from: none }, Weapon: { from: none }, Enchantment: { from: none },
  Potion: { from: function (f) { return f && { isPoison: function () { return f.poison; } }; } },
  getExtraContainerChanges: function () { return changes; },
  getContainer: function () { return []; },
  getActiveBoundItems: function () { return []; },
  createMadePotion: function (id) { built.push(id); return true; },
  createMadeEnchantment: function () { return true; },
  removeInventoryItems: function () { return true; },
  renameInventoryItems: function () { return true; },
  printConsole: function () { },
  setInventory: function (id, inv) { copies[id] = inv.entries; },
  TESModPlatform: { addItemEx: function () { }, resetContainer: function () { } },
  Form: function () { }, Ui: { isMenuOpen: function () { return false; } },
  FormType: {},
};
const stubs = { skyrimPlatform: new Proxy(game, { get: function (t, k) { return t[k]; } }) };
const importsOf = fs.readFileSync(path.join(__dirname, 'src/sync/inventory.ts'), 'utf8')
  .match(/from ["']([^"']+)["']/g).map(function (m) { return m.slice(6, -1); });
importsOf.forEach(function (from) { stubs[from] = stubs[from] || {}; });
const inventory = load('sync/inventory.ts', stubs);

const service = load('services/services/bladePoisonService.ts', {
  skyrimPlatform: stubs.skyrimPlatform,
  '../../messages': { MsgType: { PoisonWeapon: 41 } },
  '../../sync/inventory': inventory,
  './clientListener': { ClientListener: class { } },
}).BladePoisonService;

let heard = null;
let sent = [];
new service(game, {
  on: function (name, f) { if (name === 'containerChanged') { heard = f; } },
  emitter: { emit: function (name, e) { sent.push(e.message); } },
});

function blade(poisonId, hand) {
  return { baseId: DAGGER, countDelta: 1, extendDataList: [[
    { type: hand || 'Worn' }].concat(poisonId ? [{ type: 'Poison', poisonId: poisonId, count: 1 }] : [])] };
}
function gone(id, to, where) {
  sent = [];
  heard({ oldContainer: from(player), newContainer: to || null, baseObj: form(id), numItems: 1, reference: where || null });
  return sent;
}

changes = [blade(POISON)];
yes('a bottle put on the blade is told, once', JSON.stringify(gone(POISON)) ===
  JSON.stringify([{ t: 41, poisonId: POISON, weaponId: DAGGER, isLeft: false }]));
changes = [blade(POISON, 'WornLeft')];
yes('and says the left hand', gone(POISON).length === 1 && sent[0].isLeft === true);

yes('one put in a chest is not', gone(POISON, { getFormID: function () { return 0x99; } }).length === 0);
yes('a potion drunk is not', gone(POTION).length === 0);
changes = [blade(0)];
yes('one that is on no blade is not', gone(POISON).length === 0);
changes = [{ baseId: DAGGER, countDelta: 1, extendDataList: [[{ type: 'Poison', poisonId: POISON, count: 1 }]] }];
yes('nor on a blade that is not in the hand', gone(POISON).length === 0);

yes('a brewed poison is built once, under its own id',
  inventory.ensureMadePotion(BREWED, BREW) && inventory.ensureMadePotion(BREWED, BREW) && built.length === 1);
changes = [blade(BREWED)];
const read = inventory.getInventory(player).entries[0];
yes('a blade with a brewed poison is read with what is in it',
  read.poisonId === BREWED && read.poisonCount === 1 && JSON.stringify(read.madePoison) === JSON.stringify(BREW));
yes('and is told as any other', gone(BREWED).length === 1 && sent[0].poisonId === BREWED);

// The server's pack without the bottle takes it off the person here, which the
// game tells as the same event.
changes = [blade(POISON), { baseId: POISON, countDelta: 1, extendDataList: [] }];
const applied = inventory.applyInventory(player, { entries: [
  { baseId: DAGGER, count: 1, worn: true, poisonId: POISON, poisonCount: 1 }] }, false);
yes('what the server took away is not told back to it', applied !== undefined && gone(POISON).length === 0);
yes('and the next bottle is', gone(POISON).length === 1);

const other = Object.assign({}, BREW, { name: 'Other Poison' });
changes = [];
inventory.applyInventory(player, { entries: [
  { baseId: DAGGER, count: 1, poisonId: BREWED + 1, poisonCount: 1, madePoison: other }] }, false);
yes('an apply builds the brewed poison a blade names', built.indexOf(BREWED + 1) >= 0);

const equipment = load('sync/equipment.ts', { skyrimPlatform: stubs.skyrimPlatform, './inventory': inventory });
const worn = { inv: { entries: [{ baseId: DAGGER, count: 1, worn: true, enchantmentId: 0x49bb7,
  poisonId: BREWED, poisonCount: 1, madePoison: BREW }] }, numChanges: 1 };
const copy = Object.assign({}, player, { getFormID: function () { return 0xff000a00; } });
equipment.applyEquipment(copy, worn);
equipment.applyEquipment(player, worn);
yes("somebody else's copy holds the blade without the poison",
  copies[0xff000a00].length === 1 && copies[0xff000a00][0].enchantmentId === 0x49bb7 &&
  !('poisonId' in copies[0xff000a00][0]) && !('madePoison' in copies[0xff000a00][0]));
yes('and this person holds it with it', copies[0x14][0].poisonId === BREWED);

console.log('');
console.log(pass + ' passed, ' + fail + ' failed');
process.exitCode = fail ? 1 : 0;
