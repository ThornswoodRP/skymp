'use strict';

const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');

// Run the real receiver method with a simulated update and native API.
const source = fs.readFileSync(path.join(__dirname, 'src/services/services/remoteServer.ts'), 'utf8');
const method = source.match(/  private onSpellCastMessage\(event: ConnectionMessage<SpellCastMessage>\): void \{([\s\S]*?)\r?\n  \}/);
assert(method, 'find the spell receiver method');
const createReceiver = new Function('once', 'Game', 'Actor', 'remoteIdToLocalId', 'serverIdToLocalId', 'SpellType',
  'castSpellImmediate', 'interruptCast', 'return function (event) {' + method[1]
    .replace('const actorAnimationVariables: ActorAnimationVariables', 'const actorAnimationVariables')
    .replace('(id: number)', '(id)')
    .replace('(castSpellImmediate as any)', 'castSpellImmediate') + '}');

const cast = [];
const interrupted = [];
const lookedUp = [];
const scheduled = [];
const spellId = 0x01012567;
const scrollId = 0xfe012345;
const abilityId = 0x000aa934;
const staffEnchantmentId = 0x000be11f;
const wrongTypeId = 0x0005ad9d;
const forms = new Map([
  [101, { type: 'actor', getFormID: () => 101, getEquippedSpell: () => ({ getFormID: () => 0x12fcc }) }],
  [spellId, { type: 'spell', getFormID: () => spellId }],
  [scrollId, { type: 'scroll', getFormID: () => scrollId }],
  [abilityId, { type: 'spell', getFormID: () => abilityId }],
  [staffEnchantmentId, { type: 'enchantment', getFormID: () => staffEnchantmentId }],
  [wrongTypeId, { type: 'object', getFormID: () => wrongTypeId }]
]);

const receiver = createReceiver(
  (event, callback) => { assert.equal(event, 'update'); scheduled.push(callback); },
  { getFormEx: id => { lookedUp.push(id); return forms.get(id) ?? null; } },
  { from: form => form?.type === 'actor' ? form : null },
  id => ({ 1: 101, 2: 102, 3: 103 }[id] ?? 0),
  (id, mine) => id === mine ? 0x14 : ({ 11: 101, 12: 102 }[id] ?? 0),
  { Left: 0, Right: 1, Voice: 2, Instant: 3 },
  (...args) => cast.push(args),
  (...args) => interrupted.push(args)
).bind({ getMyRemoteRefrId: () => 10, sp: {
  Spell: { from: form => form?.type === 'spell' ? form : null },
  Scroll: { from: form => form?.type === 'scroll' ? form : null },
  Enchantment: { from: form => form?.type === 'enchantment' ? form : null }
} });

const animation = { booleans: [1, 0], floats: [2], integers: [3] };
const nativeAnimation = {
  booleans: new Uint8Array(animation.booleans),
  floats: new Uint8Array(animation.floats),
  integers: new Uint8Array(animation.integers)
};
function play(override) {
  const before = cast.length;
  receiver({ message: { data: {
    caster: 1, target: 2, spell: spellId, castingSource: 1,
    aimAngle: 1.25, aimHeading: 2.5, actorAnimationVariables: animation,
    ...override
  } } });
  assert.equal(cast.length, before, 'remote replay stays on the game update');
  assert.equal(scheduled.length, 1);
  scheduled.shift()();
}

play({ durationMult: 1.5 });
assert.deepEqual(cast.shift(), [101, 1, spellId, 102, 1.25, 2.5, nativeAnimation, 1.5],
  'the packet wins over a different equipped spell');
forms.get(101).getEquippedSpell = () => null;
play({ spell: scrollId, castingSource: 0 });
assert.deepEqual(cast.shift(), [101, 0, scrollId, 102, 1.25, 2.5, nativeAnimation, 1],
  'a spell-backed scroll plays even when the remote slot is empty');
play({ spell: abilityId, castingSource: 3 });
assert.deepEqual(cast.shift(), [101, 3, abilityId, 102, 1.25, 2.5, nativeAnimation, 1],
  'spell records still support instant casts');
play({ spell: staffEnchantmentId });
assert.deepEqual(cast.shift(), [101, 1, staffEnchantmentId, 102, 1.25, 2.5, nativeAnimation, 1],
  "a staff's cast plays, by the staff's enchantment (Thornswood #9590)");
for (const spell of [0, -1, 0xff000001, 0x100000000, NaN, 1.5, '123', wrongTypeId, 0x01dead00]) {
  play({ spell });
}
for (const castingSource of [-1, 1.5, 4, NaN]) play({ castingSource });
play({ caster: 3 });
assert.deepEqual(cast, [], 'invalid or runtime forms, invalid slots, and missing actors never cast');
assert(!lookedUp.includes(0xff000001), 'dynamic reference IDs are not looked up as spells');

// Thornswood #10536. The server's own cast, by an NPC it runs.
const none = { booleans: [], floats: [], integers: [] };
const noneNative = { booleans: new Uint8Array(), floats: new Uint8Array(), integers: new Uint8Array() };
play({ caster: 11, target: 10, actorAnimationVariables: none });
assert.deepEqual(cast.shift(), [101, 1, spellId, 0x14, 1.25, 2.5, noneNative, 1],
  'a server NPC casts at my own character by its server id');
play({ caster: 11, target: 12, actorAnimationVariables: none });
assert.deepEqual(cast.shift(), [101, 1, spellId, 102, 1.25, 2.5, noneNative, 1], 'or at the copy of somebody else');
play({ caster: 11, interruptCast: true, actorAnimationVariables: none });
assert.deepEqual(interrupted.splice(0), [[101, 1, noneNative]], 'and its stop finds the same copy');

lookedUp.length = 0;
play({ interruptCast: true, spell: 0 });
assert.deepEqual(interrupted, [[101, 1, nativeAnimation]]);
assert.deepEqual(lookedUp, [101], 'a stop does not look up a spell');
assert.deepEqual(cast, []);
console.log('PASS: remote casting replays the validated packet spell and preserves stops');
