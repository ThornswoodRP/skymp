'use strict';
// Thornswood #8645. A server NPC is drawn where the server put it: no lead
// along its heading, which carried a running NPC up to 74 units past each
// turn of its navmesh route and through the wall beside it. An actor another
// game moves (a person) keeps the lead, as before.
const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const { stripTypeScriptTypes } = require('node:module');

const source = fs.readFileSync(path.join(__dirname, 'src/sync/movementApply.ts'), 'utf8')
  .replace(/^import[\s\S]*?;\r?\n/gm, '')
  .replace(/^export /gm, '');
let at = [0, 0, 0];
let sent = null;
const actor = {
  getAngleZ: () => 0,
  getActorValue: () => 0,
  getSitState: () => 0,
  isDead: () => false,
  translateTo: (x, y, z, ax, ay, az, speed) => { sent = { to: [x, y, z], speed }; }
};
const distance = (a, b) => Math.hypot(a[0] - b[0], a[1] - b[1], a[2] - b[2]);
const { translateTo } = new Function('Actor', 'ObjectReferenceEx',
  stripTypeScriptTypes(source) + '\nreturn { translateTo };')(
    { from: () => actor },
    { getPos: () => at, getDistance: distance, getDistanceNoZ: (a, b) => Math.hypot(a[0] - b[0], a[1] - b[1]) });

// Running north (heading 0) at the default NPC run, 370 units a second.
const run = (pos) => ({ pos, rot: [0, 0, 0], direction: 0, runMode: 'Running', speed: 370, isInJumpState: false });
const near = (a, b) => distance(a, b) < 0.001;

// A server NPC 37 units on from where this game shows it (one 100 ms step).
at = [100, 200, 0];
sent = null;
translateTo(actor, run([100, 237, 0]), true);
assert.ok(near(sent.to, [100, 237, 0]), `server NPC goes to the place sent, got ${sent.to}`);
assert.equal(sent.speed, 370, 'server NPC moves at its own run when it is one step behind');
console.log('PASS a running server NPC is put on the place the server sent, at its own run');

// Far behind (a hitch): it catches up within 0.2 s, still to the place sent.
at = [100, 0, 0];
translateTo(actor, run([100, 237, 0]), true);
assert.ok(near(sent.to, [100, 237, 0]));
assert.ok(Math.abs(sent.speed - 237 / 0.2) < 0.001, `catch-up speed, got ${sent.speed}`);
console.log('PASS a server NPC far behind catches up within 0.2 s, to the place sent');

// The end of a leg: the place sent is the turn, and nothing is drawn past it.
at = [100, 230, 0];
translateTo(actor, run([100, 250, 0]), true);
assert.ok(near(sent.to, [100, 250, 0]), `nothing past the turn, got ${sent.to}`);
console.log('PASS a server NPC at the end of its leg is not drawn past the turn');

// A person moved by their own game keeps the lead of speed * 0.2 s.
at = [100, 200, 0];
translateTo(actor, run([100, 237, 0]), false);
assert.ok(near(sent.to, [100, 237 + 74, 0]), `a person keeps the lead, got ${sent.to}`);
assert.ok(Math.abs(sent.speed - 111 / 0.2) < 0.001);
console.log('PASS an actor another game moves keeps the lead along its heading');

// formView passes the server's say: an NPC with serverNpcHealth is routed.
const view = fs.readFileSync(path.join(__dirname, 'src/view/formView.ts'), 'utf8');
assert.match(view, /applyMovement\(refr, model\.movement, !!model\.isMyClone,\s*!model\.serverNpcHealth, !!model\.serverNpcHealth, this\.adoption\)/,
  'formView marks a server NPC as routed');
console.log('PASS the view marks a server NPC as routed');
