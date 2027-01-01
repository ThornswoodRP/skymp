// node skymp5-client/test-7763-sp3-startup.js
// Count calls across the SP3 boundary, not wall time on a shared runner.
// Run the embedded factory against the checked-in Papyrus function dump.
'use strict';

const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const vm = require('node:vm');

const root = path.join(__dirname, '../skyrim-platform/src/platform_se');
const source = fs.readFileSync(path.join(root, 'skyrim_platform/assets/sp3.js'), 'utf8');
const { types } = JSON.parse(fs.readFileSync(path.join(root, 'codegen/convert-files/FunctionsDump.txt'), 'utf8'));
const classes = Object.keys(types).sort();
const byName = new Map(classes.map(name => [name.toLowerCase(), types[name]]));
const typeFor = name => byName.get(name.toLowerCase());
const bindings = classes.reduce((n, name) =>
  n + types[name].memberFunctions.length + types[name].globalFunctions.length, 0);

// The plugin host runs this expression afresh for each load. Keep process.env
// private to the test and count reads even when a setting is absent.
const aliases = {
  SP3_CLASS_ALIASES: 'actor,,ACTOR,gAmE',
  SP3_FUNCTION_ALIASES: 'GETPLAYER,getplayer,,getFormID',
};
const reads = {};
const env = new Proxy(aliases, {
  get(target, key) {
    reads[key] = (reads[key] || 0) + 1;
    return target[key];
  },
});
const create = vm.runInNewContext(source, {
  Promise,
  require(id) {
    assert.equal(id, 'node:process');
    return { env };
  },
});

function load(client) {
  const bases = [];
  const registered = [];
  const allocations = [];
  const calls = [];
  const api = {
    _sp3ListClasses: () => classes,
    _sp3GetBaseClass(name) {
      bases.push(name);
      return typeFor(name).parent || '';
    },
    _sp3ListStaticFunctions(name) {
      registered.push(name);
      return typeFor(name).globalFunctions.map(f => f.name);
    },
    _sp3ListMethods: name => typeFor(name).memberFunctions.map(f => f.name),
    _sp3RegisterWrapObjectFunction(wrap) { this.wrap = wrap; },
    _sp3DynamicCast: obj => obj !== null,
    _sp3GetFunctionImplementation(target, name, method) {
      assert.equal(this, api);
      assert.equal(target, exports);
      const key = name + '.' + method;
      allocations.push(key);
      return function (...args) {
        calls.push({ key, self: this, args });
        if (key.toLowerCase() === 'game.getplayer') {
          return client
            ? { _sp3ObjectType: 'Actor', _skyrimPlatform_indexInPool: 7 }
            : { _sp3ObjectType: 'Actor', desc: 'player', type: 'Actor' };
        }
        if (key === 'Game.getForm') {
          const result = Promise.resolve({ _skyrimPlatform_indexInPool: 8 });
          result._sp3ObjectType = 'Form';
          return result;
        }
        return 7;
      };
    },
  };
  // Sp3Api::Register passes its exports as both arguments. ScampServer's
  // backend has no tick API and resolves VM functions during registration.
  if (client) api._sp3GetCurrentTickId = () => 0;
  const exports = client ? api : {};
  const sp = create(api, exports);
  assert.equal(sp, exports);
  return { sp, api, bases, registered, allocations, calls };
}

async function main() {
  const client = load(true);
  const { sp, bases, registered, allocations, calls } = client;
  assert.deepEqual(reads, { SP3_FUNCTION_ALIASES: 1, SP3_CLASS_ALIASES: 1 });
  assert.deepEqual(new Set(bases), new Set([...classes, ...registered]));
  assert.equal(bases.length, new Set(bases).size, 'no exact base query repeated');
  assert.ok(bases.includes('WEAPON') && bases.includes('Weapon'), 'preserve VM spellings');
  assert.ok(bases.length < classes.length * 2, 'fewer than the old two full passes');

  const server = load(false);
  assert.equal(server.allocations.length, 2 * bindings, 'both spellings registered eagerly');
  assert.deepEqual(server.registered, registered);
  for (const name of registered) {
    for (const target of [sp[name], sp[name].prototype]) {
      const eager = target === sp[name] ? server.sp[name] : server.sp[name].prototype;
      assert.deepEqual(Object.keys(target), Object.keys(eager));
      for (const key of Object.keys(target)) {
        assert.equal(typeof Object.getOwnPropertyDescriptor(target, key).value, 'function');
        assert.equal(target[key].name, eager[key].name);
      }
    }
  }
  assert.equal(allocations.length, 0, 'loading and enumerating do not allocate native callbacks');
  console.log('SP3 dump:', classes.length, 'types,', bases.length, 'base queries,',
    server.allocations.length, 'eager callbacks vs', allocations.length, 'at client startup');

  assert.equal(sp.x0, sp.Actor);
  assert.equal(sp.x2, undefined);
  assert.equal(sp.x3, sp.Game);
  assert.equal(sp.WEAPON, sp.Weapon);
  assert.equal(sp.SPELL, sp.Spell);
  assert.equal(sp.Game.y0, sp.Game.GetPlayer);
  assert.equal(sp.Game.y1, undefined);
  assert.equal(sp.Game.getplayer, undefined);
  assert.equal(sp.Game.getPlayer.name, 'getPlayer');
  assert.equal(sp.Game.GetPlayer.name, 'GetPlayer');
  assert.notEqual(sp.Game.GetPlayer, sp.Game.getPlayer);
  assert.throws(() => new sp.Actor(), /Direct construction/);
  assert.equal(sp.Actor.from(null), null);

  // A plugin may replace a public export before the first call. That must
  // not replace the captured factory, nor bind the caller as a static self.
  sp._sp3GetFunctionImplementation = () => assert.fail('looked up a changed factory');
  const actor = sp.Game.y0();
  assert.ok(actor instanceof sp.Actor && actor instanceof sp.ObjectReference && actor instanceof sp.Form);
  assert.equal(actor._skyrimPlatform_indexInPool, 7);
  assert.equal(calls[0].self, undefined);
  assert.ok(sp.Game.GetPlayer() instanceof sp.Actor);
  assert.ok(sp.Game.getPlayer() instanceof sp.Actor);
  assert.equal(actor.y3, actor.getFormID);
  assert.equal(actor.getFormID(12), 7);
  assert.equal(calls[3].self, actor);
  assert.deepEqual(calls[3].args, [12]);
  const other = sp.Actor.from({ _skyrimPlatform_indexInPool: 11 });
  assert.equal(other.y3(), 7);
  assert.equal(calls[4].self, other);
  assert.equal(other.GetFormID(), 7);
  assert.deepEqual(allocations, ['Game.GetPlayer', 'Game.getPlayer', 'Form.getFormID', 'Form.GetFormID']);
  assert.ok((await sp.Game.getForm(8)) instanceof sp.Form);
  assert.ok(sp.wrap({ _sp3ObjectType: 'Actor', _skyrimPlatform_indexInPool: 2 }) instanceof sp.Actor);
  const player = server.sp.Game.getPlayer();
  assert.equal(player.desc, 'player');
  assert.equal(player.type, 'Actor');
  assert.equal(server.allocations.length, 2 * bindings);

  aliases.SP3_CLASS_ALIASES = 'game';
  delete aliases.SP3_FUNCTION_ALIASES;
  const next = load(true);
  assert.deepEqual(reads, { SP3_FUNCTION_ALIASES: 3, SP3_CLASS_ALIASES: 3 });
  assert.equal(next.sp.x0, next.sp.Game);
  assert.equal(next.sp.Game.y0, undefined);
  assert.equal(next.allocations.length, 0);
  assert.deepEqual(next.bases, bases);
  assert.ok(next.sp.Game.GetPlayer() instanceof next.sp.Actor);
  assert.ok(!(actor instanceof next.sp.Actor));
  assert.deepEqual(next.allocations, ['Game.GetPlayer']);
  assert.ok(sp.Game.y0() instanceof sp.Actor);
  assert.throws(() => create({
    _sp3RegisterWrapObjectFunction() {},
    _sp3ListClasses: () => ['A'],
    _sp3GetBaseClass: name => name === 'A' ? 'B' : 'A',
  }, {}), /Circular dependency detected/);
  console.log('PASS #7763 SP3 startup, aliases, static and instance calls, server, reload');
}

main().catch(error => { console.error(error); process.exitCode = 1; });
