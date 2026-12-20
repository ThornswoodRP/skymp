'use strict';
// Thornswood #5814. mp.setInventoriesTogether sets two people's packs, a
// trade's, together or neither. Offline native boundary over the installed
// masters and an isolated world.
//   argv 2  the built addon (scam_native.node)
//   argv 3  a file whose loadOrder is the masters, in the game's order
const assert = require('node:assert/strict');
const fs = require('node:fs'), path = require('node:path'), os = require('node:os');
const addon = require(path.resolve(process.argv[2]));
const installed = JSON.parse(fs.readFileSync(process.argv[3], 'utf8'));
const fixture = fs.mkdtempSync(path.join(os.tmpdir(), 'tw-together-'));
process.chdir(fixture);
const dataDir = path.join(fixture, 'data');
fs.mkdirSync(path.join(dataDir, 'scripts'), { recursive: true });
const mp = new addon.ScampServer(JSON.stringify({ port: 0, maxPlayers: 2, offlineMode: true,
  dataDir, databaseDriver: 'file', databaseName: path.join(fixture, 'world'),
  loadOrder: installed.loadOrder, logLevel: 'error' }));
mp._setSelf(mp); mp.attachSaveStorage();
assert.equal(typeof mp.setInventoriesTogether, 'function', 'the together write is exposed to the gamemode');

const a = mp.createActor(0, [1, 1, 1], 0, 0x3c, 42);
const b = mp.createActor(0, [2, 2, 2], 0, 0x3c, 43);
const packA = { entries: [{ baseId: 0xf, count: 100 }, { baseId: 0x12eb7, count: 1, name: 'Keepsake', health: 1.5 }] };
const packB = { entries: [{ baseId: 0xf, count: 50 }] };
mp.set(a, 'inventory', packA);
mp.set(b, 'inventory', packB);
const unchanged = (why) => {
  assert.deepEqual(mp.get(a, 'inventory'), packA, why);
  assert.deepEqual(mp.get(b, 'inventory'), packB, why);
};

// The sword and 10 gold go to b, 5 gold back to a.
const nextA = { entries: [{ baseId: 0xf, count: 95 }] };
const nextB = { entries: [{ baseId: 0xf, count: 55 }, { baseId: 0x12eb7, count: 1, name: 'Keepsake', health: 1.5 }] };

assert.throws(() => mp.setInventoriesTogether(a, nextA, a, nextB), /two forms/);
unchanged('one form given twice changes nothing');
for (const bad of [{ entries: [{ baseId: 0xf, count: 0 }] }, { entries: [{ baseId: 0, count: 1 }] },
  { entries: [{ baseId: 0xf, count: 2 ** 32 }] }, { entries: [{ baseId: 0xf, count: -1 }] },
  { entries: [{ baseId: 0xf }] }, { nope: [] }, null]) {
  assert.throws(() => mp.setInventoriesTogether(a, nextA, b, bad), undefined, JSON.stringify(bad));
  unchanged('a refused second pack leaves the first as it was: ' + JSON.stringify(bad));
}
assert.throws(() => mp.setInventoriesTogether(a, nextA, 0x7, nextB));
unchanged('a form that is not a reference changes nothing');

// Reading the second pack replaces the first person's runtime (a death and
// revival), so the write is refused with nothing set.
assert.equal(mp.setInventoriesTogether(a, nextA, b, { toJSON() {
  mp.set(a, 'isDead', true); mp.set(a, 'isDead', false); return nextB;
} }), false);
unchanged('a person replaced while the packs were read gets nothing written');

assert.equal(mp.setInventoriesTogether(a, nextA, b, nextB), true);
assert.deepEqual(mp.get(a, 'inventory'), nextA);
assert.deepEqual(mp.get(b, 'inventory'), nextB);
console.log('PASS setInventoriesTogether: both packs or neither, refusals change nothing');

// A normal completed sale includes the seller's record in the same saved packs.
const activity = 'thornswoodCommittedActivity';
mp.makeProperty(activity, { isVisibleByOwner: false, isVisibleByNeighbors: false, updateOwner: '', updateNeighbor: '' });
const returnedA = { entries: [{ baseId: 0xf, count: 85 }, { baseId: 0x12eb7, count: 1, name: 'Keepsake', health: 1.5 }] };
const returnedB = { entries: [{ baseId: 0xf, count: 65 }] };
assert.throws(() => mp.setInventoriesTogether(a, returnedA, b, returnedB, 1), /Sale record/);
assert.deepEqual(mp.get(a, 'inventory'), nextA);
assert.deepEqual(mp.get(b, 'inventory'), nextB);
assert.equal(mp.setInventoriesTogether(a, returnedA, b, returnedB, 2), true);
assert.deepEqual(mp.get(b, activity), { sold: 1, saleGold: 10 });
assert.equal(mp.get(a, activity), null);
assert.throws(() => mp.setInventoriesTogether(a, returnedA, b, returnedB, 2), /Sale record/);
assert.deepEqual(mp.get(b, activity), { sold: 1, saleGold: 10 });
assert.throws(() => mp.setInventoriesTogether(a, nextA, b, nextB, 4), /Invalid sale kind/);
console.log('PASS atomic sale activity: seller orientation, exact receipt, refusal, and no duplicate');
