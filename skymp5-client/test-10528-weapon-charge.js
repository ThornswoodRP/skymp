// test-10528-weapon-charge.js
//
//     node skymp5-client/test-10528-weapon-charge.js
//
// Thornswood #10528. An enchanted weapon runs out by the server's count, and a
// filled soul gem used on it in the game's own menu is told to the server.
//
// WHAT THIS RUNS. The real weaponChargeService.ts over the real inventory.ts and
// equipment.ts, their types taken off, over a stand-in game whose pack is the
// extra lists the native hands out.
//
// What it checks:
//   1. the server's charge is set on the weapon in that hand and on the value
//      the game reads, up or down;
//   2. a gem used is told once with the weapon it filled, in the hand or in the
//      pack, of two alike the one that changed, and what it had;
//   3. an emptied star is told when the menu closes;
//   4. a gem dropped, stored or taken by the server is not, nor counted against
//      the next one;
//   5. a charge the two packs disagree on moves nothing, two swords of one kind
//      stay two stacks, an empty one is given as empty and a full one as full.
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

const FIRE = 0x896ae;   // holds 500
const PETTY = 0x2e4e3;  // a petty soul in its record
const GEM = 0x2e4e6;    // a common gem, its soul on the piece
const STAR = 0x63b27;
const SOULS = {};
SOULS[PETTY] = 1; SOULS[GEM] = 0; SOULS[STAR] = 0;

const values = { RightItemCharge: 0, LeftItemCharge: 0 };
const worn = [];
const added = [];
const removed = [];
const copies = {};
let changes = [];
const player = {
  removeAllItems: function () { }, unequipAll: function () { }, unequipSpell: function () { },
  getEquippedSpell: function () { return null; },
  getFormID: function () { return 0x14; },
  getBaseObject: function () { return { getFormID: function () { return 7; } }; },
  isEquipped: function () { return false; }, queueNiNodeUpdate: function () { },
  getActorValue: function (n) { return values[n]; },
  restoreActorValue: function (n, by) { if (!(by > 0)) { throw new Error('restore ' + by); } values[n] += by; },
  damageActorValue: function (n, by) { if (!(by > 0)) { throw new Error('damage ' + by); } values[n] -= by; },
};
function form(id) {
  return { getFormID: function () { return id; }, getType: function () { return 0; }, getName: function () { return ''; } };
}
const from = function (f) { return f || null; };
const none = function () { return null; };
const game = {
  storage: {},
  Game: { getPlayer: function () { return player; }, getFormEx: form },
  Actor: { from: from }, ActorBase: { from: from }, ObjectReference: Object.assign(function () { }, { from: from }),
  Ammo: { from: none }, Enchantment: { from: none }, Potion: { from: none },
  Weapon: { from: function (f) { return f && f.getFormID() === FIRE ? { getEnchantmentValue: function () { return 500; } } : null; } },
  SoulGem: { from: function (f) {
    return f && f.getFormID() in SOULS
      ? Object.assign({}, f, { getSoulSize: function () { return SOULS[f.getFormID()]; } }) : null;
  } },
  getExtraContainerChanges: function () { return changes; },
  getContainer: function () { return []; },
  getActiveBoundItems: function () { return []; },
  createMadePotion: function () { return true; },
  createMadeEnchantment: function () { return true; },
  removeInventoryItems: function (refr, base) { removed.push(base); return true; },
  renameInventoryItems: function () { return true; },
  setWornCharge: function (base, isLeft, charge) { worn.push([base, isLeft, charge]); },
  printConsole: function () { },
  setInventory: function (id, inv) { copies[id] = inv.entries; },
  TESModPlatform: {
    addItemEx: function (refr, f, count, health, ench, max, rm, charge) { added.push([f.getFormID(), count, charge]); },
    resetContainer: function () { }, pushWornState: function () { },
  },
  Form: function () { }, Ui: { isMenuOpen: function () { return false; } },
  FormType: {},
};
const stubs = { skyrimPlatform: game };
fs.readFileSync(path.join(__dirname, 'src/sync/inventory.ts'), 'utf8')
  .match(/from ["']([^"']+)["']/g).map(function (m) { return m.slice(6, -1); })
  .forEach(function (f) { stubs[f] = stubs[f] || {}; });
const inventory = load('sync/inventory.ts', stubs);
const Service = load('services/services/weaponChargeService.ts', {
  skyrimPlatform: game,
  '../../messages': { MsgType: { WeaponCharge: 42, RefillWeapon: 43 } },
  '../../sync/inventory': inventory,
  '../events/connectionMessage': {}, '../messages/weaponChargeMessage': {},
  './clientListener': { ClientListener: class { } },
}).WeaponChargeService;

const on = {};
const heard = {};
let sent = [];
new Service(game, {
  on: function (name, f) { on[name] = f; },
  once: function (name, f) { f(); },
  emitter: {
    on: function (name, f) { heard[name] = f; },
    emit: function (name, e) { sent.push(e.message); },
  },
});

// A sword: what is left on it (none for full), and where it is.
function sword(charge, hand) {
  const list = [];
  if (hand) { list.push({ type: hand }); }
  if (charge !== undefined) { list.push({ type: 'Charge', charge: charge }); }
  return list;
}
function swords() { return { baseId: FIRE, countDelta: arguments.length, extendDataList: Array.from(arguments) }; }
function gems(base, n) { return { baseId: base, countDelta: n, extendDataList: [] }; }
function soulIn(base, soul) { return { baseId: base, countDelta: 1, extendDataList: [[{ type: 'Soul', soul: soul }]] }; }
function open() { sent = []; on.menuOpen({ name: 'InventoryMenu' }); }
function close() { on.menuClose({ name: 'InventoryMenu' }); }
function gemLeft(base, to, reference) {
  on.containerChanged({ oldContainer: player, newContainer: to || null, baseObj: form(base), numItems: 1, reference: reference || null });
}

heard.weaponChargeMessage({ message: { t: 42, weaponId: FIRE, isLeft: false, charge: 480 } });
yes("1. the server's charge is set on the weapon in the right hand",
  JSON.stringify(worn) === JSON.stringify([[FIRE, false, 480]]) && values.RightItemCharge === 480);
heard.weaponChargeMessage({ message: { t: 42, weaponId: FIRE, isLeft: false, charge: 300 } });
heard.weaponChargeMessage({ message: { t: 42, weaponId: FIRE, isLeft: true, charge: 20 } });
yes('   down as well as up, and in the left one',
  values.RightItemCharge === 300 && values.LeftItemCharge === 20 && worn[2][1] === true);

values.RightItemCharge = 100;
changes = [swords(sword(100, 'Worn')), gems(PETTY, 2)];
open();
changes = [swords(sword(100, 'Worn')), gems(PETTY, 1)];
values.RightItemCharge = 350;
gemLeft(PETTY);
yes('2. a gem used on the weapon in the hand is told, though only the value rose',
  JSON.stringify(sent) === JSON.stringify([{ t: 43, gemId: PETTY, soul: 1, weaponId: FIRE,
    enchantmentId: 0, isWorn: true, isLeft: false, chargeBefore: 100 }]));
close();
yes('   once', sent.length === 1);

changes = [swords(sword(), sword(40), sword(90)), soulIn(GEM, 3)];
open();
changes = [swords(sword(), sword(40), sword())];
gemLeft(GEM);
yes('   one in the pack is told from its like by what it had, with the soul in the gem',
  sent.length === 1 && sent[0].isWorn === false && sent[0].chargeBefore === 90 &&
  sent[0].gemId === GEM && sent[0].soul === 3);
close();

changes = [swords(sword(0)), soulIn(STAR, 5)];
open();
changes = [swords(sword()), gems(STAR, 1)];
close();
yes('3. an emptied star is told when the menu closes, on an empty sword',
  sent.length === 1 && sent[0].gemId === STAR && sent[0].soul === 5 && sent[0].chargeBefore === 0);

changes = [swords(sword(100)), gems(PETTY, 4)];
open();
changes = [swords(sword(100)), gems(PETTY, 3)];
gemLeft(PETTY, null, form(0xff000123));
changes = [swords(sword(100)), gems(PETTY, 2)];
gemLeft(PETTY, form(0x99));
yes('4. a gem dropped or stored is not told', sent.length === 0);
changes = [swords(sword(350)), gems(PETTY, 1)];
gemLeft(PETTY);
yes('   and the next one used is told alone', sent.length === 1);
close();

changes = [swords(sword(100)), gems(PETTY, 1)];
open();
inventory.applyInventory(player, { entries: [{ baseId: FIRE, count: 1, chargePercent: 100 }] }, false, true);
changes = [swords(sword(100))];
gemLeft(PETTY);
close();
yes('   nor is one the server took', sent.length === 0);

added.length = 0; removed.length = 0;
changes = [swords(sword(480, 'Worn'))];
inventory.applyInventory(player, { entries: [{ baseId: FIRE, count: 1, chargePercent: 474.7 }] }, false, true);
yes('5. a charge the packs disagree on takes nothing away and adds nothing', !added.length && !removed.length);
changes = [swords(sword(), sword(40), sword(500))];
const read = inventory.getInventory(player).entries;
yes('   a used one and a full one are two stacks, and the game\'s full charge is full',
  read.length === 2 && read.some(function (e) { return e.count === 2 && e.chargePercent === undefined; }) &&
  read.some(function (e) { return e.count === 1 && e.chargePercent === 40; }));
changes = [];
inventory.applyInventory(player, { entries: [
  { baseId: FIRE, count: 1, chargePercent: 0, worn: true }, { baseId: FIRE, count: 1 }] }, false, false);
yes('   an empty one is given with 0 and a full one with none',
  added.some(function (a) { return a[2] === 0; }) && added.some(function (a) { return a[2] === -1; }));

const equipment = load('sync/equipment.ts', { skyrimPlatform: game, './inventory': inventory });
const outfit = { inv: { entries: [{ baseId: FIRE, count: 1, worn: true, chargePercent: 40 }] }, numChanges: 1 };
equipment.applyEquipment(Object.assign({}, player, { getFormID: function () { return 0xff000a00; } }), outfit);
yes("   somebody else's copy says nothing of it", !('chargePercent' in copies[0xff000a00][0]));

console.log('');
console.log(pass + ' passed, ' + fail + ' failed');
process.exitCode = fail ? 1 : 0;
