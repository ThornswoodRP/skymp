// test-10192-npc-shot-aim.js
//
//     node skymp5-client/test-10192-npc-shot-aim.js
//
// Thornswood #10192. The event that lets a server NPC's arrow go names whom
// it is shot at, by the server's form id. This game aims its own copy of the
// archer there (setShotTarget, ShotAimApi.cpp in skyrim-platform), before it
// plays the event.
//
// WHAT THIS RUNS. The real view/formView.ts with its types stripped, its
// aimShot called on a view, over stand-ins for the client's modules.
'use strict';

const fs = require('fs');
const path = require('path');

const FILE = process.env.FORMVIEW || path.join(__dirname, 'src', 'view', 'formView.ts');

let failed = 0;
function same(what, got, want) {
  const ok = JSON.stringify(got) === JSON.stringify(want);
  if (!ok) { failed++; }
  console.log((ok ? 'PASS  ' : 'FAIL  ') + what + (ok ? '' : ': got ' + JSON.stringify(got)));
}

function toJs(src) {
  const mod = require('module');
  if (typeof mod.stripTypeScriptTypes === 'function') { return mod.stripTypeScriptTypes(src, { mode: 'transform' }); }
  const ts = require('typescript');
  return ts.transpileModule(src, { compilerOptions: { target: ts.ScriptTarget.ES2019, module: ts.ModuleKind.ESNext } }).outputText;
}

const ARCHER = 0xff000900;        // the copy drawn here
const ME = 0xff000005;            // my character, as the server knows it
const OTHER = 0xff000006;         // another person, drawn here as ff000901
const PLACED = 0x1a66e;           // a placed NPC, drawn here as ff000902
const local = { [OTHER]: 0xff000901, [PLACED + 0x100000000]: 0xff000902 };

// The real one of worldViewMisc.ts, over the copies above.
const misc = fs.readFileSync(path.join(__dirname, 'src', 'view', 'worldViewMisc.ts'), 'utf8').split('\r').join('');
const helper = /^export const serverIdToLocalId = [\s\S]*?^};/m.exec(misc)[0].replace(/^export /, '');
const serverIdToLocalId = new Function('remoteIdToLocalId', toJs(helper) + '\nreturn serverIdToLocalId;')((id) => local[id] || 0);

const aims = [];
const stubs = {
  skyrimPlatform: { setShotTarget: (shooter, target) => { aims.push([shooter, target]); } },
  './worldViewMisc': { serverIdToLocalId },
  '../services/spApiInteractor': { SpApiInteractor: { getControllerInstance: () => ({
    lookupListener: () => ({ getMyRemoteRefrId: () => ME }) }) } },
};
let js = toJs(fs.readFileSync(FILE, 'utf8').split('\r').join(''));
js = js.replace(/^import\s+\{([^}]*)\}\s+from\s+["']([^"']+)["'];?/gm, (m, names, from) =>
  'var { ' + names.replace(/\btype\s+/g, '').replace(/\s+as\s+/g, ': ') + ' } = __stub(' + JSON.stringify(from) + ');');
js = js.replace(/^export\s+/gm, '') + '\nreturn FormView;';
const FormView = new Function('__stub', js)((from) => stubs[from] || {});

// What a view of the archer that last played event number 4 aims at.
function aimed(animation) {
  aims.length = 0;
  FormView.prototype.aimShot.call({ refrId: ARCHER, animState: { lastNumChanges: 4 } }, animation);
  return aims.slice();
}
const loose = (aimedAt, numChanges) => ({ animEventName: 'attackRelease', numChanges: numChanges || 5, aimedAt });

same('1. a shot at me is aimed at my own character', aimed(loose(ME)), [[ARCHER, 0x14]]);
same('2. a shot at somebody else is aimed at who I see them as', aimed(loose(OTHER)), [[ARCHER, 0xff000901]]);
same('3. and a shot at a placed NPC too', aimed(loose(PLACED)), [[ARCHER, 0xff000902]]);
same('4. somebody not drawn here: no aim is left standing', aimed(loose(0xff000007)), [[ARCHER, 0]]);
same('5. an event played already aims nothing', aimed(loose(ME, 4)), []);
same('6. nor does an event that names nobody', aimed({ animEventName: 'attackStart', numChanges: 5 }), []);

console.log(failed ? failed + ' failed' : 'all passed');
process.exit(failed ? 1 : 0);
