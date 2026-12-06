// test-template-save-hands.js
//
//     node skymp5-client/test-template-save-hands.js
//
// Thornswood #7466, #6488 and #6592 (and #2039, #3101 before them): a
// character draws and swings an axe nobody can see and that is in no pack.
// SkyrimPlatform builds every starting save from skyrim-platform's
// assets/template.ess (LoadGame.cpp). That save was made by a coc from the
// main menu, which hands the character the Player record's starting gear, and
// it was saved holding it: the player's change form listed the iron armour
// outfit and an Iron War Axe (0x13790), worn, and both of its saved behaviour
// graphs said iRightHandType 3, a war axe in the right hand.
//
// What it checks:
//   1. the template reads, and has a change form for the player (0x14);
//   2. the player's pack in it holds nothing (the server sends the pack);
//   3. every saved iRightHandType of the player is 0, nothing in the hand,
//      and there is one for each of the two graphs;
//   3b. the player's form names no hand equip slot (RightHand 0x13F42 and the
//      rest) and no Iron War Axe: the third copy, in the actor's own record,
//      which is why the template was made again on 6 Dec 2026;
//   4. the reader sees a held item when one is there: a copy of the template
//      with the axe put back in the pack, worn, and the graphs at 3 reads as
//      holding it.
//
// TEMPLATE=<file> runs 1 to 3b against another save; against the template
// before 30 Nov checks 2, 3 and 3b fail, and against the one of 30 Nov 3b.
'use strict';

const fs = require('fs');
const path = require('path');
const T = require(path.join(__dirname, '..', 'misc', 'thornswood', 'template-save.js'));

let pass = 0, fail = 0;
function yes(what, cond) {
  if (cond) { pass++; console.log('PASS  ' + what); } else { fail++; console.log('FAIL  ' + what); }
}

const file = process.env.TEMPLATE || T.TEMPLATE;
let save = null, h = null;
try { save = T.read(fs.readFileSync(file)); h = T.hands(save); } catch (e) { console.log('      ' + e.message); }
yes('the template save reads and has a change form for the player', !!h);

const entries = h ? h.pack.entries : [];
yes('the player\'s pack in it holds nothing (' + entries.length + ' entries)', !!h && entries.length === 0);
for (const e of entries) console.log('      ' + (e.baseId === null ? '?' : e.baseId.toString(16)) + ' delta ' + e.delta + (e.worn ? ' worn' : ''));

const types = h ? h.rightHandTypes : [];
yes('both saved behaviour graphs say nothing is in the right hand (' + types.map((t) => t.value).join(', ') + ')',
  types.length === 2 && types.every((t) => t.value === 0));

const slotted = h ? T.handProblems(save).filter((p) => /hand slot/.test(p)) : ['no player'];
const axe = h ? h.data.indexOf(Buffer.from([0x41, 0x37, 0x90])) : 0;
yes('the player\'s form names no hand slot and no Iron War Axe (' + slotted.length + ', ' + axe + ')',
  slotted.length === 0 && axe === -1);
for (const p of slotted) console.log('      ' + p);

if (h) {
  // A copy of the template with the axe put back the way the coc save had it:
  // one pack entry, RefID 0x413790 (Skyrim.esm 0x13790), count delta 0, one
  // extra list holding the worn extra (22), and the graphs at 3.
  const f = h.form;
  const axe = Buffer.from([0x04, 0x41, 0x37, 0x90, 0, 0, 0, 0, 0x04, 0x04, 22]);
  const data = Buffer.concat([h.data.subarray(0, h.pack.begin), axe, h.data.subarray(h.pack.end)]);
  for (const t of h.rightHandTypes) data.writeInt32LE(3, t.valueAt + axe.length - (h.pack.end - h.pack.begin));
  const head = Buffer.from(save.flat.subarray(f.at, f.dataAt));
  head.writeUInt16LE(data.length, 9);
  const planted = T.read(T.rewrite(save, [], new Map([[f, Buffer.concat([head, data])]])));
  const b = T.hands(planted);
  yes('...and the reader sees the axe when it is there, worn, with the graphs at 3',
    f.width === 1 && f.l2 === 0 &&
    b.pack.entries.length === 1 && b.pack.entries[0].baseId === 0x13790 && b.pack.entries[0].worn &&
    b.rightHandTypes.length === 2 && b.rightHandTypes.every((t) => t.value === 3) &&
    T.handProblems(planted).filter((p) => !/hand slot/.test(p)).length === 3);
}

console.log('\n' + pass + ' passed, ' + fail + ' failed');
process.exit(fail ? 1 : 0);
