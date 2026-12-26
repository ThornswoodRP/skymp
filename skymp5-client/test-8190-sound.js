// THORNSWOOD (Thornswood #8190). Run with node skymp5-client/test-8190-sound.js.
'use strict';
const assert = require('node:assert/strict');
const fs = require('node:fs');
const { stripTypeScriptTypes } = require('node:module');
const { EventEmitter } = require('node:events');
const file = __dirname + '/src/services/services/spSnippetService.ts';
const service = stripTypeScriptTypes(fs.readFileSync(file, 'utf8'), { mode: 'transform' })
  .replace(/^import .*$/gm, '').replace('export class', 'class');
const Service = new Function('ClientListener', 'remoteIdToLocalId',
  service + '\nreturn SpSnippetService;')(class {}, form => form);
const emitter = new EventEmitter();
const stopped = [];
let instance = 101;
const sound = {
  play(...args) {
    assert.deepEqual(args, [11]);
    return instance++;
  },
};
const sp = {
  Sound: {
    from: form => form === 30 ? sound : null,
    stopInstance: number => stopped.push(number),
  },
  Game: { getFormEx: id => id },
  ObjectReference: { from: form => form },
};
const client = new Service(sp, { emitter });
const play = handle => client.run({
  class: 'Sound', function: 'play', selfId: 30,
  arguments: [{type: 'ObjectReference', formId: 11}, handle],
});
const stop = handle => client.run({
  class: 'Sound', function: 'stopInstance', selfId: 0, arguments: [handle],
});

(async () => {
  // Two plays on the same reference, then a stop before the next update.
  const first = play(4);
  const second = play(8);
  await stop(8);
  await Promise.all([first, second]);
  await stop(8);
  await stop(101); // a local number cannot stop an unrelated effect
  assert.deepEqual(stopped, [102]);
  await stop(4);
  assert.deepEqual(stopped, [102, 101]);

  instance = -1;
  await play(9);
  await stop(9);
  assert.deepEqual(stopped, [102, 101]);
  await play(10); // zero is valid
  emitter.emit('connectionDisconnect');
  emitter.emit('connectionAccepted');
  await stop(10);
  assert.deepEqual(stopped, [102, 101, 0]);
  console.log('Sound stops use the local instance of the original play.');
})().catch(error => { console.error(error); process.exitCode = 1; });
