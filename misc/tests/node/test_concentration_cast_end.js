'use strict';
const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const vm = require('node:vm');
const root = path.resolve(__dirname, '../../..');
const ts = require(require.resolve('typescript', { paths: [path.join(root, 'skymp5-client')] }));
const client = 'skymp5-client/src/services/services/magicSyncService.ts';
const text = name => fs.readFileSync(path.join(root, name), 'utf8');
const js = ts.transpileModule(text(client), {
  compilerOptions: { module: ts.ModuleKind.CommonJS, target: ts.ScriptTarget.ES2019 }
}).outputText;

function player() {
  const active = new Map();
  const sent = [], castOrder = [], events = {}, nextUpdate = [];
  const actor = { getFormID: () => 0x14, getEquippedSpell: () => true };
  let leave;
  const sp = {
    Game: { getPlayer: () => actor, getFormEx: id => id },
    Keyword: { from: id => id },
    SpellType: { Left: 0, Right: 1 },
    getActiveConcentrationSpell: (actorId, source) => {
      assert.equal(actorId, 0x14);
      return active.get(source) || 0;
    },
    getAnimationVariablesFromActor: () => ({ booleans: [], floats: [], integers: [] }),
    hooks: { sendAnimationEvent: { add: hooks => { leave = hooks.leave; } } }
  };
  function dependencies(name) {
    if (name === 'skyrimPlatform') return sp;
    if (name.endsWith('/worldViewMisc')) return { localIdToRemoteId: id => id, remoteIdToLocalId: id => id };
    if (name.endsWith('/clientListener')) return { ClientListener: class {} };
    if (name.endsWith('/messages')) return { MsgType: { SpellCast: 1, UpdateAnimVariables: 2 } };
    return {};
  }
  const box = { exports: {}, require: dependencies };
  vm.runInNewContext(js, box, { filename: client });
  const service = new box.exports.MagicSyncService(sp, {
    on(name, fn) { events[name] = fn; },
    once(name, fn) { if (name === 'update') nextUpdate.push(fn); },
    emitter: {
      on(name, fn) { events[name] = fn; },
      emit(name, envelope) {
        if (name === 'flushPlayerEquipment') castOrder.push('equipment');
        if (name === 'sendMessage' && envelope.message.t === 1) {
          sent.push(envelope);
          if (!envelope.message.data.interruptCast) castOrder.push('cast');
        }
      }
    }
  });
  return {
    sent, castOrder,
    isCastingHealing: () => service.isCastingHealing(),
    connect() { events.connectionAccepted(); },
    // effects: what each of the spell's effects does, as the game's records say.
    cast(source, id, concentration = true, effects = []) {
      if (concentration) active.set(source, id);
      const spell = {
        getFormID: () => id,
        getNumEffects: () => effects.length,
        getNthEffectArea: i => effects[i].area || 0,
        getNthEffectMagicEffect: i => ({
          getDeliveryType: () => effects[i].delivery || 0,
          hasKeyword: keyword => keyword === 0x1ceb0 && effects[i].heals === true
        })
      };
      events.spellCast({ caster: actor, castingSource: source, spell, isConcentration: concentration });
    },
    end(source) { active.delete(source); },
    animate(name) { if (leave) leave({ animEventName: name, animationSucceeded: true }); },
    update() { nextUpdate.splice(0).forEach(fn => fn()); events.update(); },
    stops: () => sent.filter(m => m.message.data.interruptCast).map(m => [m.message.data.castingSource, m.message.data.spell, m.reliability])
  };
}

{
  const p = player();
  p.cast(0, 100);
  p.cast(1, 101);
  assert.deepEqual(p.castOrder, ['equipment', 'cast', 'equipment', 'cast'],
    'the pending outfit precedes each local cast');
  p.update();
  assert.deepEqual(p.stops(), []);
  p.end(0);
  p.update();
  assert.deepEqual(p.stops(), [[0, 100, 'reliable']], 'the released hand stops even without an equipped animation');
  p.end(1);
  p.update();
  p.update();
  assert.deepEqual(p.stops(), [[0, 100, 'reliable'], [1, 101, 'reliable']], 'the other hand stops independently and only once');
  assert.equal(p.sent[0].message.data.interruptCast, false, 'a stop never mutates the earlier start');
}
{
  const p = player();
  p.cast(1, 101);
  p.animate('mlh_equipped_event');
  p.update();
  assert.deepEqual(p.stops(), [], 'equipping the other hand does not stop a continuing stream');
  p.cast(0, 102, false);
  p.update();
  assert.deepEqual(p.stops(), [], 'projectile spells do not send a concentration stop');
  p.animate('mlh_equipped_event');
  p.update();
  assert.deepEqual(p.stops(), [[0, 102, 'reliable']], 'ordinary spells retain their existing animation stop');
}

{
  const p = player();
  const heals = { heals: true };
  p.cast(1, 200, true, [{}]);
  assert.equal(p.isCastingHealing(), false, 'a stream that heals nobody is not healing');
  p.cast(1, 201, true, [{ heals: true, delivery: 3 }]);
  assert.equal(p.isCastingHealing(), false, 'nor is one that heals whoever it is aimed at (Healing Hands)');
  p.cast(1, 202, true, [{ heals: true, area: 15 }]);
  assert.equal(p.isCastingHealing(), false, 'nor one that heals only those around');
  p.cast(1, 203, true, [heals, { heals: true, area: 15 }]);
  assert.equal(p.isCastingHealing(), true, 'Grand Healing heals its caster as well as those around');
  p.end(1);
  p.update();
  assert.equal(p.isCastingHealing(), false, 'no more once the hand lets it go');
  p.sent.length = 0;
  p.cast(0, 0x12fcc, true, [heals]);
  assert.equal(p.isCastingHealing(), true);
  p.connect();
  assert.equal(p.isCastingHealing(), false, 'the previous connection cannot keep healing active');
  p.end(0);
  p.update();
  assert.deepEqual(p.stops(), [], 'the new connection does not send or use a stale cast');
}

const server = text('skymp5-server/cpp/server_guest_lib/ActionListener.cpp').split('void ActionListener::OnSpellCast(')[1];
assert(server.indexOf('if (spellCastData.interruptCast)') < server.indexOf('equipment.IsSpellEquipped'),
  'an owned cast can stop after the hand loses the spell');
const receiver = text('skyrim-platform/src/platform_se/skyrim_platform/MagicApi.cpp')
  .split('Napi::Value MagicApi::InterruptCast(')[1].split('Napi::Value MagicApi::GetAnimationVariablesFromActor(')[0];
assert(!receiver.includes('if (!isAnimationVariablesApplied)'), 'optional animation state cannot block the actual stop');
console.log('Concentration start, per-hand release and stop forwarding passed.');
