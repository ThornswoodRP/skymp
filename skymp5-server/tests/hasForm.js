'use strict';
// Thornswood #10195. mp.hasForm says whether the world holds a form, with no
// exception for one it does not: a get of such a form throws, and the engine
// writes every throw to the log as an error.
//
// argv 2 the built addon, argv 3 a file whose loadOrder is the game's masters.
const assert = require('node:assert/strict');
const fs = require('node:fs'), path = require('node:path'), os = require('node:os');
const addon = require(path.resolve(process.argv[2]));
const installed = JSON.parse(fs.readFileSync(process.argv[3], 'utf8'));
assert(Array.isArray(installed.loadOrder) && installed.loadOrder.length);
const fixture = fs.mkdtempSync(path.join(os.tmpdir(), 'tw-has-form-'));
process.chdir(fixture);
const dataDir = path.join(fixture, 'data');
fs.mkdirSync(path.join(dataDir, 'scripts'), {recursive: true});
const mp = new addon.ScampServer(JSON.stringify({port: 0, maxPlayers: 2,
  offlineMode: true, dataDir, databaseDriver: 'file',
  databaseName: path.join(fixture, 'world'), loadOrder: installed.loadOrder,
  logLevel: 'error'}));
mp._setSelf(mp);
mp.attachSaveStorage();

// What get says of the same form: the two must agree on every id.
const gets = id => {
  try { mp.get(id, 'pos'); return true; } catch (e) {
    assert.equal(e.message, 'Form with id 0x' + id.toString(16) + " doesn't exist");
    return false;
  }
};

const barrel = 0x4cc2d; // placed in Whiterun, not in memory before it is asked for
const before = mp.getLoadedFormCount();
assert.equal(mp.hasForm(barrel), true);
assert(mp.getLoadedFormCount() > before, 'it is loaded, as get loads it');
assert.equal(gets(barrel), true);

for (const id of [0xffffff, 0xff00abcd, 0]) {
  assert.equal(mp.hasForm(id), false, id.toString(16) + ' is nobody\'s');
}
assert.equal(gets(0xffffff), false);
assert.equal(gets(0xff00abcd), false);

const actor = mp.createActor(0, [1, 1, 1], 0, 0x3c, 42);
assert.equal(mp.hasForm(actor), true);
mp.destroyActor(actor);
assert.equal(mp.hasForm(actor), false, 'a destroyed character is gone');
assert.equal(gets(actor), false);

for (const bad of [undefined, null, '14', {}]) assert.throws(() => mp.hasForm(bad));
console.log('PASS hasForm answers for held, unheld, made and destroyed forms');
process.exit(0);
