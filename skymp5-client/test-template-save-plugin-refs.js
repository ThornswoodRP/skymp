// test-template-save-plugin-refs.js
//
//     node skymp5-client/test-template-save-plugin-refs.js
//
// Thornswood #7515. SkyrimPlatform builds every starting save from
// skyrim-platform's assets/template.ess (LoadGame.cpp), a new game of the base
// game made with only the five masters loaded. Skyrim applies a save's change
// form over the plugins, so where the template saved the base game's state of
// a reference Thornswood's plugins change, the base game won: 14 actors
// Thornswood-Last.esp turns off were saved with their form flags and loaded
// on, and 1104 more change forms carried a position, a drawn leveled actor, a
// pack or the like over a reference the plugins change (the class of the
// locked town doors, #7510).
//
// What it checks:
//   1. the kept list of the references Thornswood's plugins change reads
//      (misc/thornswood/plugin-refs.js, thornswood-plugin-refs.txt.gz), says
//      which recipe and plugin it was read from, and holds references of the
//      masters (Thornswood-Last.esp turns tens of thousands off);
//   2. the template reads, and no REFR or ACHR change form in it carries
//      state over a reference in the list; one that only marks its reference
//      promoted, or holds extra data no plugin can, may stay;
//   3. the check finds one when it is there: a copy of the template in which
//      a kept change form for a listed reference is given the form flags
//      reads as one, and the same copy against a list without that
//      reference reads as none;
//   4. the player's own change form is never one, whatever the list says.
//
// TEMPLATE=<file> runs it against another save; against the template before
// the change check 2 fails with 1118.
// THORNSWOOD=<checkout> also reads that checkout's content build
// (game/data/last-plugin.recipe and game/content) and fails when the kept list
// is not what it reads; misc/thornswood/plugin-refs.js --write <checkout>
// makes it so.
'use strict';

const fs = require('fs');
const path = require('path');
const T = require(path.join(__dirname, '..', 'misc', 'thornswood', 'template-save.js'));
const R = require(path.join(__dirname, '..', 'misc', 'thornswood', 'plugin-refs.js'));

let pass = 0, fail = 0;
function yes(what, cond) {
  if (cond) { pass++; console.log('PASS  ' + what); } else { fail++; console.log('FAIL  ' + what); }
}

let list = null;
try { list = R.readList(); } catch (e) { console.log('      ' + e.message); }
const skyrim = list ? [...list.refs].filter((k) => k.endsWith(':skyrim.esm')).length : 0;
yes('the kept list reads, ' + (list ? list.refs.size : 0) + ' references, ' + skyrim + ' of Skyrim.esm',
  !!list && skyrim > 10000);
yes('...and says what it was read from',
  !!list && list.from.some((l) => /^Thornswood-Last\.esp recipe [0-9a-f]{64}, \d+ records$/.test(l)) &&
  list.from.some((l) => /^Thornswood-Content\.esp [0-9a-f]{64}, \d+ records$/.test(l)));

if (process.env.THORNSWOOD) {
  let now = null;
  try { now = R.readCheckout(process.env.THORNSWOOD); } catch (e) { console.log('      ' + e.message); }
  const missing = now && list ? [...now.refs].filter((k) => !list.refs.has(k)) : [];
  const extra = now && list ? [...list.refs].filter((k) => !now.refs.has(k)) : [];
  yes('the kept list is what ' + process.env.THORNSWOOD + ' reads (' + missing.length + ' missing, ' +
    extra.length + ' no longer changed)', !!now && !!list && missing.length === 0 && extra.length === 0);
  for (const k of missing.slice(0, 10)) console.log('      missing ' + k);
}

const file = process.env.TEMPLATE || T.TEMPLATE;
let save = null;
try { save = T.read(fs.readFileSync(file)); } catch (e) { console.log('      ' + e.message); }
yes('the template save reads, ' + (save ? save.forms.length : 0) + ' change forms', !!save && save.forms.length > 1000);

const over = save && list ? T.overrides(save, list.refs) : [];
yes('no REFR or ACHR change form in it carries state over a reference the plugins change (' + over.length + ')',
  !!save && !!list && over.length === 0);
for (const f of over.slice(0, 20)) console.log('      ' + T.name(save, f) + ' flags 0x' + (f.flags >>> 0).toString(16));

if (save && list) {
  // A form the rule keeps: a listed reference whose form says nothing a plugin says.
  const kept = save.forms.find((f) => (f.type === 0 || f.type === 1) && f.formId !== T.PLAYER_REF &&
    list.refs.has(T.refKey(save, f)) && ((f.flags & ~T.SAYS_NOTHING_A_PLUGIN_SAYS) >>> 0) === 0);
  yes('the template keeps a listed reference\'s promoted-only form to plant on', !!kept);
  if (kept) {
    const flat = Buffer.from(save.flat);
    flat.writeUInt32LE((kept.flags | 0x1) >>> 0, kept.at + 3); // CHANGE_FORM_FLAGS
    const head = Buffer.from(flat.subarray(0, save.shotEnd));
    head.writeUInt16LE(0, save.compressionAt);
    const planted = T.read(Buffer.concat([head, flat.subarray(save.shotEnd)]));
    yes('...the check finds it once it carries form flags',
      T.overrides(planted, list.refs).length === over.length + 1);
    const without = new Set(list.refs);
    without.delete(T.refKey(save, kept));
    yes('...and not against a list without its reference', T.overrides(planted, without).length === over.length);
  }
  const player = save.forms.find((f) => f.type === 1 && f.formId === T.PLAYER_REF);
  const withPlayer = new Set(list.refs);
  withPlayer.add(T.refKey(save, player));
  yes('the player\'s own change form is never one', !!player && T.overrides(save, withPlayer).length === over.length);
}

console.log('\n' + pass + ' passed, ' + fail + ' failed');
process.exit(fail ? 1 : 0);
