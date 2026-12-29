// test-template-save-plugin-records.js
//
//     node skymp5-client/test-template-save-plugin-records.js
//
// Thornswood #7515 and #8365. SkyrimPlatform builds every starting save from
// skyrim-platform's assets/template.ess (LoadGame.cpp), a new game of the base
// game made with only the five masters loaded. Skyrim applies a save's change
// form over the plugins, so where the template saved the base game's state of
// a record Thornswood's plugins change, the base game won: 14 actors
// Thornswood-Last.esp turns off loaded on and 1104 more reference forms
// carried a position, a drawn leveled actor, a pack or the like (#7515); 379
// quests it stops were saved running, the gate guard's stop talk among them,
// and 110 cells it overrides carried saved flags (#8365). The class of the
// locked town doors (#7510).
//
// What it checks:
//   1. the kept list of the records Thornswood's plugins change reads
//      (misc/thornswood/plugin-records.js, thornswood-plugin-records.txt.gz),
//      says which recipe and plugin it was read from, and holds the masters'
//      references, quests and cells;
//   2. the template reads, and no change form in it carries state over a
//      record in the list; a REFR or ACHR form that only marks its reference
//      promoted, or holds extra data no plugin can, may stay unless a city plugin moves the door;
//   3. the check finds one when it is there: a kept reference form given the
//      form flags, and a kept quest form once its quest is in the list;
//   4. no placed actor of the masters carries any state, whatever the list says
//      (Thornswood #8366): the list is one content build's, and each new
//      build changes other actors. One given a place is found;
//   5. the player's own forms (0x14, 0x7) are never one, whatever the list says.
//
// TEMPLATE=<file> runs it against another save; against the template before
// #7515 check 2 fails with 1607, and before #8365 with 489.
// THORNSWOOD=<checkout> also holds the template to that checkout's own
// content build (game/data/last-plugin.recipe and game/content), read the way
// the kept list was: Thornswood's tests/test-8366-starting-save.js runs this
// over each content build with the engine at its pin. When it fails,
// misc/thornswood/plugin-records.js --write <checkout> and then
// misc/thornswood/template-save.js --write make the list and the template
// again.
'use strict';

const fs = require('fs');
const path = require('path');
const T = require(path.join(__dirname, '..', 'misc', 'thornswood', 'template-save.js'));
const R = require(path.join(__dirname, '..', 'misc', 'thornswood', 'plugin-records.js'));

let pass = 0, fail = 0;
function yes(what, cond) {
  if (cond) { pass++; console.log('PASS  ' + what); } else { fail++; console.log('FAIL  ' + what); }
}

let list = null;
try { list = R.readList(); } catch (e) { console.log('      ' + e.message); }
const of = (plugin) => (list ? [...list.records].filter((k) => k.endsWith(':' + plugin)).length : 0);
yes('the kept list reads, ' + (list ? list.records.size : 0) + ' records, ' + of('skyrim.esm') + ' of Skyrim.esm',
  !!list && of('skyrim.esm') > 10000);
yes('...and says what it was read from',
  !!list && list.from.some((l) => /^Thornswood-Last\.esp recipe [0-9a-f]{64}, \d+ records$/.test(l)) &&
  list.from.some((l) => /^Thornswood-Content\.esp [0-9a-f]{64}, \d+ records$/.test(l)));
// DialogueWhiterunGuardGateStop, a quest Thornswood-Last.esp stops; Whiterun's
// Arcadia's Cauldron, a cell Thornswood-Content.esp changes.
yes('...and holds a stopped quest and a changed cell', !!list && list.records.has('d1984:skyrim.esm') &&
  list.records.has('165b6:skyrim.esm'));

let build = null;
if (process.env.THORNSWOOD) {
  try { build = R.readCheckout(process.env.THORNSWOOD); } catch (e) { console.log('      ' + e.message); }
  yes('the content build of ' + process.env.THORNSWOOD + ' reads', !!build);
  if (build) for (const l of build.from) console.log('      ' + l);
  if (build && list) {
    const added = [...build.records].filter((k) => !list.records.has(k)).length;
    const gone = [...list.records].filter((k) => !build.records.has(k)).length;
    console.log('      it changes ' + added + ' record(s) the kept list does not hold, and no longer ' + gone + ' it does');
  }
}

const file = process.env.TEMPLATE || T.TEMPLATE;
let save = null;
try { save = T.read(fs.readFileSync(file)); } catch (e) { console.log('      ' + e.message); }
yes('the template save reads, ' + (save ? save.forms.length : 0) + ' change forms', !!save && save.forms.length > 1000);

const over = save && list ? T.overrides(save, list.records) : [];
yes('no change form in it carries state over a record the kept list holds (' + over.length + ')',
  !!save && !!list && over.length === 0);
for (const f of over.slice(0, 20)) console.log('      ' + T.name(save, f) + ' type ' + f.type + ' flags 0x' + (f.flags >>> 0).toString(16));
const actors = save ? T.placedActors(save) : [];
yes('no placed actor of the masters carries state of the saved game (' + actors.length + ')', !!save && actors.length === 0);
for (const f of actors.slice(0, 20)) console.log('      ' + T.name(save, f) + ' flags 0x' + (f.flags >>> 0).toString(16));
// The city mods move this gate outside Thornswood's record list. Even a
// promoted REFR can set its position (#9523).
yes('the starting save leaves the Windhelm docks gate to its plugins',
  !!save && !save.forms.some((f) => f.type === 0 && T.refKey(save, f) === 'a17d3:skyrim.esm'));
const lingering = save && list ? T.stoppedQuestData(save, list.records) : null;
yes('no stopped quest has a saved quest-static reference',
  !!lingering && lingering.removed === 0);

if (process.env.THORNSWOOD) {
  const now = save && build ? T.overrides(save, build.records) : [];
  yes('no change form in it carries state over a record that content build changes (' + now.length + ')',
    !!save && !!build && now.length === 0);
  for (const f of now.slice(0, 20)) console.log('      ' + T.name(save, f) + ' type ' + f.type + ' flags 0x' + (f.flags >>> 0).toString(16));
  const nowQuests = save && build ? T.stoppedQuestData(save, build.records) : null;
  yes('the starting save has no quest-static reference changed by this content build',
    !!nowQuests && nowQuests.removed === 0);
}

if (save && list) {
  // Plant the gate with the exact flags from the original template. A
  // reference in another master can have the same local ID.
  const gate = { formId: 0xa17d3, type: 0, flags: 0x82000000 };
  const doors = T.movedDoors({ plugins: save.plugins, forms: [
    gate, { ...gate, formId: 0x010a17d3 }, { ...gate, formId: 0xa17d2 }, { ...gate, type: 1 },
  ] });
  yes('the city gate check catches the promoted door even without a list, and only that door',
    doors.length === 1 && doors[0] === gate);
  // A form the rule keeps: a listed reference whose form says nothing a plugin says.
  const kept = save.forms.find((f) => (f.type === 0 || f.type === 1) && f.formId !== T.PLAYER_REF &&
    list.records.has(T.refKey(save, f)) && ((f.flags & ~T.SAYS_NOTHING_A_PLUGIN_SAYS) >>> 0) === 0);
  yes('the template keeps a listed reference\'s promoted-only form to plant on', !!kept);
  if (kept) {
    const flat = Buffer.from(save.flat);
    flat.writeUInt32LE((kept.flags | 0x1) >>> 0, kept.at + 3); // CHANGE_FORM_FLAGS
    const head = Buffer.from(flat.subarray(0, save.shotEnd));
    head.writeUInt16LE(0, save.compressionAt);
    const planted = T.read(Buffer.concat([head, flat.subarray(save.shotEnd)]));
    yes('...the check finds it once it carries form flags',
      T.overrides(planted, list.records).length === over.length + 1);
    const without = new Set(list.records);
    without.delete(T.refKey(save, kept));
    yes('...and not against a list without its reference', T.overrides(planted, without).length === over.length);
  }
  // A placed actor's form that says nothing a plugin says, given a place, on no list.
  const actor = save.forms.find((f) => f.type === 1 && f.formId !== T.PLAYER_REF && T.refKey(save, f) !== null &&
    ((f.flags & ~T.SAYS_NOTHING_A_PLUGIN_SAYS) >>> 0) === 0);
  yes('the template keeps a placed actor\'s promoted-only form to plant on', !!actor);
  if (actor) {
    const flat = Buffer.from(save.flat);
    flat.writeUInt32LE((actor.flags | 0x2) >>> 0, actor.at + 3); // CHANGE_REFR_MOVE
    const head = Buffer.from(flat.subarray(0, save.shotEnd));
    head.writeUInt16LE(0, save.compressionAt);
    yes('...and it is found once it carries a place',
      T.placedActors(T.read(Buffer.concat([head, flat.subarray(save.shotEnd)]))).length === actors.length + 1);
  }
  // A quest the template keeps, because the plugins leave it alone.
  const quest = save.forms.find((f) => f.type === 8 && !list.records.has(T.refKey(save, f)));
  const withQuest = new Set(list.records);
  if (quest) withQuest.add(T.refKey(save, quest));
  yes('a kept quest form is found once the list holds its quest',
    !!quest && T.overrides(save, withQuest).length === over.length + 1);
  yes('the template retains quest-static references to quests it does not stop', lingering.retained > 0);
  const mine = new Set(list.records);
  for (const id of [T.PLAYER_REF, T.PLAYER_BASE]) {
    const f = save.forms.find((x) => x.formId === id);
    if (f) mine.add(T.refKey(save, f));
  }
  yes('the player\'s own forms are never one', T.overrides(save, mine).length === over.length);
}

console.log('\n' + pass + ' passed, ' + fail + ' failed');
process.exit(fail ? 1 : 0);
