'use strict';
// Thornswood #4566. Run the actual drop handler, including its event subscription.
const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const { stripTypeScriptTypes } = require('node:module');
const source = name => stripTypeScriptTypes(
  fs.readFileSync(path.join(__dirname, 'src', name + '.ts'), 'utf8'),
  {mode:'transform'}).replace(/^import .*$/gm, '').replace(/^export /gm, '');
const MsgType = new Function(source('messages') + '\nreturn MsgType;')();
const Drop = new Function('ClientListener', 'MsgType', 'SweetTaffySweetCantDropService',
  'WorldCleanerService', 'logTrace', source('services/services/dropItemService') +
  '\nreturn DropItemService;')(class {}, MsgType, 'items', 'world', () => {});
const baseId = 0x05982008;
const form = id => ({ getFormID: () => id, getName: () => 'Book' });
const player = {...form(0x14), getPositionX:()=>0, getPositionY:()=>0, getPositionZ:()=>0};
const baseObj = form(baseId);
const chosen = 0xff000111, neighbour = 0xff000112;
function run(change = {}, state = {}) {
  const messages = [], removed = [], lookups = [];
  let onChange;
  function reference(id) {
    return {...form(id), getBaseObject: () => state.wrongBase ? form(baseId+1) : baseObj,
      isDeleted: () => !!state.deleted, delete: async () => { removed.push(id); }};
  }
  const sp = {
    Game:{getPlayer: () => state.noPlayer ? null : player, getFormEx:reference,
      findRandomReferenceOfType() { return reference(neighbour); }},
    ObjectReference:{from:r=>r}, Ui:{isMenuOpen:name=> !state.closed && name==='InventoryMenu'}
  };
  const controller = {
    on(event, handler) {assert.equal(event,'containerChanged');onChange=handler;},
    lookupListener(key) {
      if (key === 'items') return {canDropOrPutItem:id=>id===baseId&&!state.blocked};
      assert.equal(key,'world');
      return {getWcProtection(id) {lookups.push(id);return state.protected ? 1 : 0;}};
    },
    emitter:{emit(what, packet) {
      assert.equal(what,'sendMessage');
      assert.equal(packet.reliability,'reliable');
      messages.push(packet.message);
    }}
  };
  new Drop(sp, controller);
  onChange({oldContainer:player, reference:reference(chosen), baseObj, numItems:2, ...change});
  return {messages,removed,lookups};
}
for (const name of ['Letters (book 100000000001)', 'Letters (book 100000000002)', '雪 (book 100000000003)', 'Key to Honeyside']) {
  assert.deepEqual(run({droppedName:name}),{
    messages:[{t:44,baseId,count:2,name}], removed:[chosen], lookups:[chosen]});
}
assert.deepEqual(run(), {messages:[{t:19,baseId,count:2}],removed:[chosen],lookups:[chosen]});
// Inventory reconciliation can set the item's own name on a plain stack.
assert.deepEqual(run({droppedName:'Book'}).messages, [{t:19,baseId,count:2}]);
assert.deepEqual(run({droppedName:''}).messages, [{t:44,baseId,count:2,name:''}]);
for (const change of [{reference:null},{reference:undefined},{newContainer:player},{newContainer:form(0x90)},
    {oldContainer:form(9)},{oldContainer:null},{baseObj:null},{numItems:-1},{numItems:0}]) {
  const r = run(change);
  assert.deepEqual(r.messages,[]);
  assert.deepEqual(r.removed,[]);
}
for(const condition of ['closed','wrongBase','deleted','protected','blocked','noPlayer']) {
  const r = run({droppedName:'Letters (book 100000000002)'}, {[condition]:true});
  assert.deepEqual(r.messages,[],condition);
  assert.deepEqual(r.removed,[],condition);
}
console.log('PASS  a named drop carries the selected label and touches only its world reference');
console.log('PASS  ordinary drops, held references and unrelated pack changes');
