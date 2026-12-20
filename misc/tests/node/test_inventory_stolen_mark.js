'use strict';
// Thornswood #9080. Items were marked stolen wrongly, or not at all.
//
// The client never read the game's stolen mark (ExtraOwnership) off a pack
// item and addItemEx never wrote one, so what the server gave (a pickup off
// the ground, the pack at login) came plain, and a mark the game put on by
// itself (steal mode in a chest) was never the server's. The server now
// keeps whose an item was on the entry (Inventory::ExtraData::owner) and
// sends it; this loads the real inventory.ts over a stand-in game whose
// addItemEx does what the native one does (PapyrusTESModPlatform.cpp: a list
// with ExtraOwnership for an add pushed with pushOwnerState, none for arrows)
// and checks:
//   - stolen units the server sends arrive marked, plain ones plain, and the
//     next pass finds nothing to do;
//   - a person's mark (a character id, no form in this game) arrives as the
//     game's stand-in form and still equals the server's entry;
//   - a mark the server does not hold is taken away and the units come back
//     plain, and the other way round;
//   - what the player form or the player's faction owns reads as no mark;
//   - arrows carry no mark on either side, so a stolen arrow never loops;
//   - stolen units are taken away from the marked list, plain from plain.
// INVENTORY=<file> runs it against another inventory.ts (the one before the
// change fails the marking cases).
const fs = require('node:fs'), path = require('node:path'), vm = require('node:vm');
const ts = require('../../../skymp5-client/node_modules/typescript');
const file = process.env.INVENTORY ||
  path.join(__dirname, '../../../skymp5-client/src/sync/inventory.ts');
const js = ts.transpileModule(fs.readFileSync(file, 'utf8'), {
  compilerOptions: { module: ts.ModuleKind.CommonJS, target: ts.ScriptTarget.ES2018 },
}).outputText;

let pass = 0, fail = 0;
function yes(what, cond) {
  if (cond) { pass++; console.log('PASS  ' + what); } else { fail++; console.log('FAIL  ' + what); }
}

const FIREWOOD = 0x6f993, ARROW = 0x1397d, SWORD = 0x12eb7;
const BANNERED_MARE_OWNER = 0x1a67e; // an NPC of the load order
const PERSON = 0xff000123; // a character: no form in this game
const STAND_IN = 0xff0000aa; // the faction the native makes for people
const PLAYER_FACTION = 0xdb1;
const NAMES = { [FIREWOOD]: 'Firewood', [ARROW]: 'Iron Arrow', [SWORD]: 'Iron Sword' };
const FormType = { Misc: 32, Potion: 46, Ingredient: 30, Weapon: 41, Armor: 26, Book: 27, SoulGem: 52, Key: 45,
  Ammo: 42 };
const TYPES = { [FIREWOOD]: FormType.Misc, [ARROW]: FormType.Ammo, [SWORD]: FormType.Weapon };
const BASE = 7;

function makeGame() {
  const game = { lists: [], loose: {}, calls: [], owner: 0, console: [] };
  class Form {
    constructor(id) { this.id = id; }
    getFormID() { return this.id; }
    getName() { return NAMES[this.id] || ''; }
    getType() { return TYPES[this.id] || FormType.Weapon; }
  }
  class ObjectReference extends Form {
    getBaseObject() { return new Form(BASE); }
    removeAllItems() { game.calls.push(['removeAllItems']); }
  }
  const pc = new ObjectReference(0x14);
  const sp = {
    Form, ObjectReference, FormType,
    Game: { getFormEx: (id) => (NAMES[id] || id === BANNERED_MARE_OWNER ? new Form(id) : null) },
    Ammo: { from: (f) => (f && f.getFormID() === ARROW ? f : null) },
    Actor: { from: () => null },
    Enchantment: { from: f => f }, Potion: { from: f => f },
    printConsole: (...a) => { game.console.push(a.join(' ')); },
    storage: { basesResetExists: true, basesReset: new Set([BASE]) },
    getContainer: () => [],
    getExtraContainerChanges: () => {
      const byBase = new Map();
      const entry = (baseId) => {
        if (!byBase.has(baseId)) byBase.set(baseId, { baseId, countDelta: 0, extendDataList: [] });
        return byBase.get(baseId);
      };
      for (const l of game.lists) {
        const e = entry(l.baseId);
        e.countDelta += l.count;
        const extras = [];
        if (l.count !== 1) extras.push({ type: 'Count', count: l.count });
        if (l.name) extras.push({ type: 'TextDisplayData', name: l.name });
        if (l.ownerId) extras.push({ type: 'Ownership', ownerId: l.ownerId });
        e.extendDataList.push(extras);
      }
      for (const k of Object.keys(game.loose)) entry(Number(k)).countDelta += game.loose[k];
      return [...byBase.values()];
    },
    renameInventoryItems: () => false,
    removeInventoryItems: (refrId, baseId, listCount, indexes, counts, plain) => {
      game.calls.push(['remove', baseId, indexes.slice(), counts.slice(), plain]);
      const lists = game.lists.filter((l) => l.baseId === baseId);
      if (lists.length !== listCount) return false;
      indexes.forEach((i, k) => { lists[i].count -= counts[k]; });
      game.lists = game.lists.filter((l) => l.count > 0);
      game.loose[baseId] = (game.loose[baseId] || 0) - plain;
      return true;
    },
    TESModPlatform: {
      resetContainer() {},
      pushWornState() {},
      pushOwnerState(ownerId) { game.owner = ownerId >>> 0; },
      addItemEx(refr, f, count, health, ench, maxCharge, rm, charge, name) {
        const ownerId = game.owner;
        game.owner = 0;
        game.calls.push(['addItemEx', f.getFormID(), count, name, ownerId]);
        if (count <= 0) return;
        // The native's OwnerFormOf: a form of the load order is itself, a
        // person the stand-in faction. Arrows get no list at all.
        const mark = !ownerId ? 0 : (ownerId < 0xff000000 && sp.Game.getFormEx(ownerId) ? ownerId : STAND_IN);
        if (f.getFormID() === ARROW || (!name && !mark)) {
          game.loose[f.getFormID()] = (game.loose[f.getFormID()] || 0) + count;
          return;
        }
        const l = { baseId: f.getFormID(), count, name };
        if (mark) l.ownerId = mark;
        game.lists.push(l);
      },
    },
  };
  const sandbox = { exports: {}, require: (m) => (m === 'skyrimPlatform' ? sp : {}) };
  sandbox.module = { exports: sandbox.exports };
  vm.runInNewContext(js, sandbox);
  game.inv = sandbox.exports;
  game.apply = (entries) => game.inv.applyInventory(pc, { entries }, false, true);
  return game;
}

const marked = (g, baseId) => g.lists.filter((l) => l.baseId === baseId && l.ownerId).reduce((n, l) => n + l.count, 0);
const plain = (g, baseId) => g.lists.filter((l) => l.baseId === baseId && !l.ownerId).reduce((n, l) => n + l.count, 0) +
  (g.loose[baseId] || 0);

// Stolen and plain firewood from the server.
{
  const g = makeGame();
  const server = [{ baseId: FIREWOOD, count: 3, owner: BANNERED_MARE_OWNER }, { baseId: FIREWOOD, count: 2 }];
  g.apply(server);
  yes('three stolen Firewood arrive marked as the owner\'s', marked(g, FIREWOOD) === 3 &&
    g.lists.some((l) => l.ownerId === BANNERED_MARE_OWNER));
  yes('  and two plain ones plain', plain(g, FIREWOOD) === 2);
  g.calls.length = 0;
  g.apply(server);
  yes('  and the next pass finds nothing to do', g.calls.length === 0);
}

// A person's mark: no form here, the stand-in faction stands for them.
{
  const g = makeGame();
  const server = [{ baseId: SWORD, count: 1, name: 'Iron Sword (85%)', owner: PERSON }];
  g.apply(server);
  yes('a sword taken from a person arrives marked', marked(g, SWORD) === 1 &&
    g.lists[0].ownerId === STAND_IN);
  yes('  pushed with the person\'s id', g.calls.some((c) => c[0] === 'addItemEx' && c[4] === PERSON));
  g.calls.length = 0;
  g.apply(server);
  yes('  and the stand-in\'s mark equals the server\'s entry', g.calls.length === 0);
}

// The server holds no mark where the game holds one (steal mode in a chest
// the server says is shared), and the other way round.
{
  const g = makeGame();
  g.lists.push({ baseId: SWORD, count: 1, name: 'Iron Sword (85%)', ownerId: BANNERED_MARE_OWNER });
  g.apply([{ baseId: SWORD, count: 1, name: 'Iron Sword (85%)' }]);
  yes('a mark the server does not hold is taken away', marked(g, SWORD) === 0);
  yes('  and the sword is back plain', plain(g, SWORD) === 1);
  g.calls.length = 0;
  g.apply([{ baseId: SWORD, count: 1, name: 'Iron Sword (85%)', owner: PERSON }]);
  yes('a mark the server holds and the game does not is put on', marked(g, SWORD) === 1 && plain(g, SWORD) === 0);
}

// The player's own: no mark.
{
  const g = makeGame();
  g.lists.push({ baseId: SWORD, count: 1, name: 'Iron Sword (85%)', ownerId: PLAYER_FACTION });
  g.apply([{ baseId: SWORD, count: 1, name: 'Iron Sword (85%)' }]);
  yes('what the player\'s faction owns reads as no mark', g.calls.length === 0);
  g.lists = [{ baseId: SWORD, count: 1, name: 'Iron Sword (85%)', ownerId: 0x7 }];
  g.calls.length = 0;
  g.apply([{ baseId: SWORD, count: 1, name: 'Iron Sword (85%)' }]);
  yes('  and so does what the player form owns', g.calls.length === 0);
}

// Arrows carry no mark on either side.
{
  const g = makeGame();
  const server = [{ baseId: ARROW, count: 12, owner: BANNERED_MARE_OWNER }];
  g.apply(server);
  yes('stolen arrows arrive', plain(g, ARROW) === 12);
  g.calls.length = 0;
  g.apply(server);
  yes('  and the next pass finds nothing to do (no loop over a mark arrows never carry)', g.calls.length === 0);
}

// Taking away stolen units takes the marked list, plain units the plain ones.
{
  const g = makeGame();
  g.apply([{ baseId: FIREWOOD, count: 3, owner: BANNERED_MARE_OWNER }, { baseId: FIREWOOD, count: 2 }]);
  g.calls.length = 0;
  g.apply([{ baseId: FIREWOOD, count: 1, owner: BANNERED_MARE_OWNER }, { baseId: FIREWOOD, count: 2 }]);
  yes('two stolen taken away leave one stolen', marked(g, FIREWOOD) === 1);
  yes('  and the two plain ones', plain(g, FIREWOOD) === 2);
  g.calls.length = 0;
  g.apply([{ baseId: FIREWOOD, count: 1, owner: BANNERED_MARE_OWNER }]);
  yes('two plain taken away leave the stolen one', marked(g, FIREWOOD) === 1 && plain(g, FIREWOOD) === 0);
}

// Worn gear says nothing of whose it was (equipment.ts drops the mark).
{
  const src = fs.readFileSync(path.join(__dirname, '../../../skymp5-client/src/sync/equipment.ts'), 'utf8');
  yes('the equipment report drops the stolen mark', /delete r\.owner;/.test(src));
}

console.log(`${pass} passed, ${fail} failed`);
process.exit(fail ? 1 : 0);
