'use strict';
const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const { stripTypeScriptTypes } = require('node:module');

const source = fs.readFileSync(path.join(__dirname, 'src/sync/movementApply.ts'), 'utf8')
  .replace(/^import[\s\S]*?;\r?\n/gm, '')
  .replace(/^export /gm, '');
const measurements = [];
let yaw = 0;
const actor = {
  getAngleZ: () => yaw,
  keepOffsetFromActor: (...args) => measurements.push(['keep', args[6]]),
  getActorValue: () => 0,
  getSitState: () => 0,
  isDead: () => false,
  translateTo: (...args) => measurements.push(['translate', args[5]])
};
const measure = new Function('Actor', 'ObjectReferenceEx',
  stripTypeScriptTypes(source) + '\nreturn { keepOffsetFromActor, translateTo };')(
    { from: () => actor }, { getPos: () => [0, 0, 0], getDistance: () => 0, getDistanceNoZ: () => 0 });
function compare(current, target, runMode = 'Standing') {
  yaw = current;
  measurements.length = 0;
  const movement = { pos: [0, 0, 0], rot: [0, 0, target], direction: 0, runMode };
  measure.translateTo(actor, movement);
  measure.keepOffsetFromActor(actor, movement);
  return measurements.slice();
}

assert.deepEqual(compare(359, 1), [['keep', 0]], 'standing yaw at north does not force a full turn');
assert.deepEqual(compare(1, 359), [['keep', 0]]);
assert.deepEqual(compare(355, 5), [['keep', 10]]);
assert.deepEqual(compare(5, 355), [['keep', -10]]);
assert.deepEqual(compare(0, 90), [['translate', 90], ['keep', 90]], 'a genuine turn still replicates');
assert.deepEqual(compare(350, 10, 'Walking'), [['translate', 10], ['keep', 20]], 'moving actors keep positional interpolation');
console.log('PASS movement heading at north and ordinary turns');
