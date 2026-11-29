// test-template-save-locks.js
//
//     node skymp5-client/test-template-save-locks.js
//
// Thornswood #7510. SkyrimPlatform builds every starting save from
// skyrim-platform's assets/template.ess (LoadGame.cpp). Upstream's template is
// a save of a played game, and 65 of its REFR change forms carried a saved
// lock (CHANGE_OBJECT_EXTRA_LOCK). Skyrim takes a saved lock over the
// plugins, so 63 town doors loaded locked on every client, Whiterun Stables
// and Arnleif and Sons among them, though Thornswood-Last.esp takes the lock
// off each one.
//
// What it checks:
//   1. the template reads (misc/thornswood/template-save.js, which also says
//      how it was rewritten), its change forms ending where the next table
//      starts;
//   2. no REFR change form in it carries a lock;
//   3. the reader finds a lock when one is there: a copy of the template
//      with one REFR change form's flags given the lock bit reads as one.
//
// TEMPLATE=<file> runs it against another save; against the template before
// the change check 2 fails with 65.
'use strict';

const fs = require('fs');
const path = require('path');
const T = require(path.join(__dirname, '..', 'misc', 'thornswood', 'template-save.js'));

let pass = 0, fail = 0;
function yes(what, cond) {
  if (cond) { pass++; console.log('PASS  ' + what); } else { fail++; console.log('FAIL  ' + what); }
}

const file = process.env.TEMPLATE || T.TEMPLATE;
let save = null;
try { save = T.read(fs.readFileSync(file)); } catch (e) { console.log('      ' + e.message); }
yes('the template save reads, ' + (save ? save.forms.length : 0) + ' change forms', !!save && save.forms.length > 1000);

const found = save ? T.locks(save) : [];
yes('no REFR change form in it carries a lock (' + found.length + ')', !!save && found.length === 0);
for (const f of found.slice(0, 20)) console.log('      ' + T.name(save, f));

if (save) {
  const refr = save.forms.find((f) => f.type === 0 && !(f.flags & T.CHANGE_OBJECT_EXTRA_LOCK));
  const flat = Buffer.from(save.flat);
  flat.writeUInt32LE(refr.flags | T.CHANGE_OBJECT_EXTRA_LOCK, refr.at + 3);
  // Put it back as a save with an uncompressed body, which the reader takes too.
  const head = Buffer.from(flat.subarray(0, save.shotEnd));
  head.writeUInt16LE(0, save.compressionAt);
  const planted = T.read(Buffer.concat([head, flat.subarray(save.shotEnd)]));
  yes('...and the reader finds one when a change form has it', T.locks(planted).length === found.length + 1);
}

console.log('\n' + pass + ' passed, ' + fail + ' failed');
process.exit(fail ? 1 : 0);
