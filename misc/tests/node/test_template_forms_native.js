'use strict';
// Thornswood #9799. A leveled NPC is drawn from the server's template chain.
//
//     node misc/tests/node/test_template_forms_native.js
//
// The server draws a leveled NPC's template chain and sends it. The client
// left TESModPlatform.evaluateLeveledNpc off because it crashed ("getLeveledBase
// crashes too often"), so it spawned the head NPC and the game drew the
// leveled list again: the name, look and spells could differ from the
// server's (a Forsworn briarheart that became a Hagraven at Serpent's Bluff).
// The crash: evaluateLeveledNpc handed CopyFromTemplateForms the address of a
// BSTArray, cast to TESActorBase**, and the game read the array's header as
// actor bases.
//
//   1. test_template_forms_native.cpp, built against the real
//      TemplateFormsFor.h: every flag reads the template, and an array's
//      header read the old way gives none of them the template;
//   2. evaluateLeveledNpc hands the game TemplateFormsFor::Make, not a cast
//      array;
//   3. formView spawns what getLeveledBase builds before the head NPC;
//   4. the real getLeveledBase evaluates the server's chain once for each
//      chain it is sent, a new chain again, and a failed one is not retried.
const assert = require('node:assert/strict');
const fs = require('node:fs'), path = require('node:path'), os = require('node:os'), cp = require('node:child_process');
const { stripTypeScriptTypes } = require('node:module');

const ROOT = path.join(__dirname, '..', '..', '..');
const headers = path.join(ROOT, 'skyrim-platform', 'src', 'platform_se', 'skyrim_platform');
if (!fs.existsSync(path.join(headers, 'TemplateFormsFor.h'))) throw Error('TemplateFormsFor.h missing');

// 1. The native fixture.
const work = fs.mkdtempSync(path.join(os.tmpdir(), 'thornswood-native-templateforms-'));
try {
  const fixture = path.join(__dirname, 'test_template_forms_native.cpp');
  const exe = path.join(work, process.platform === 'win32' ? 'templateforms.exe' : 'templateforms');
  const {command: compiler, env} = require('./cxx').compiler();
  const args = process.platform === 'win32'
    ? ['/nologo', '/EHsc', '/std:c++17', '/I' + headers, '/Fe:' + exe, '/Fo:' + path.join(work, 'templateforms.obj'), fixture]
    : ['-std=c++17', '-I' + headers, fixture, '-o', exe];
  const build = cp.spawnSync(compiler, args, {encoding: 'utf8', cwd: work, env});
  process.stdout.write(build.stdout || ''); process.stderr.write(build.stderr || '');
  if (build.error) throw build.error;
  assert.equal(build.status, 0, 'the native fixture builds');
  const run = cp.spawnSync(exe, [], {encoding: 'utf8'});
  process.stdout.write(run.stdout || ''); process.stderr.write(run.stderr || '');
  assert.equal(run.status, 0, 'the native fixture passes');
} finally {
  const parent = fs.realpathSync(os.tmpdir());
  const target = fs.realpathSync(work);
  if (path.dirname(target).toLowerCase() !== parent.toLowerCase() || !path.basename(target).startsWith('thornswood-native-templateforms-')) throw Error('Unsafe test cleanup target');
  fs.rmSync(target, {recursive: true, force: true});
}

// 2. evaluateLeveledNpc's call.
const platform = fs.readFileSync(path.join(headers, 'PapyrusTESModPlatform.cpp'), 'utf8');
const evalStart = platform.indexOf('RE::TESNPC* TESModPlatform::EvaluateLeveledNpc(');
assert.ok(evalStart >= 0, 'EvaluateLeveledNpc is defined');
const evalBody = platform.slice(evalStart, platform.indexOf('\n}\n', evalStart));
assert.match(evalBody, /TemplateFormsFor::Make<RE::TESActorBase>\(\s*cursorStack\.back\(\)\)/,
  'the array is made from the template built just before');
assert.match(evalBody, /CopyFromTemplateForms\(templateForms\.data\(\)\)/,
  'CopyFromTemplateForms is handed that array');
assert.doesNotMatch(evalBody, /reinterpret_cast<RE::TESActorBase\s*\*\*>/,
  'no array is cast to TESActorBase**');
console.log('PASS evaluateLeveledNpc hands the game the template in every entry');

// 3. formView spawns the evaluated base first.
const viewPath = path.join(ROOT, 'skymp5-client', 'src', 'view', 'formView.ts');
const view = fs.readFileSync(viewPath, 'utf8');
assert.match(view, /^\s*let base = Game\.getFormEx\(this\.getLeveledBase\(templateChain\)\);/m,
  'the base spawned is the one built from the chain');
assert.match(view, /getLeveledBase\(templateChain\)\);\s*\r?\n\s*if \(base === null\) \{\s*\r?\n\s*base = Game\.getFormEx\(model\.baseId/,
  'the head NPC is spawned only when no chain base is built');
console.log('PASS formView spawns the NPC the server drew before its head NPC');

// 4. The real getLeveledBase.
const start = view.indexOf('  private getLeveledBase(');
assert.ok(start >= 0, 'getLeveledBase is in formView.ts');
const crlfEnd = view.indexOf('\n  }\r\n', start);
const end = crlfEnd >= 0 ? crlfEnd : view.indexOf('\n  }\n', start);
const method = view.slice(start, end + 4).replace('private getLeveledBase', 'getLeveledBase');
const calls = [];
const results = new Map([['10,20', 0xff000801], ['10,30', 0xff000802]]);
const TESModPlatform = {
  evaluateLeveledNpc: (s) => { calls.push(s); const id = results.get(s); return id ? { getFormID: () => id } : null; },
};
const logged = [];
const printConsole = (...a) => logged.push(a.join(' '));
const View = new Function('TESModPlatform', 'printConsole',
  stripTypeScriptTypes('class V {\n' + method + '\n leveledBaseId = 0;\n leveledBaseChain = "";\n}\n') + '\nreturn V;')(TESModPlatform, printConsole);
const v = new View();
assert.equal(v.getLeveledBase(undefined), 0, 'no chain, no leveled base');
assert.equal(v.getLeveledBase([10, 20]), 0xff000801, 'the chain the server sent is built');
assert.equal(v.getLeveledBase([10, 20]), 0xff000801);
assert.deepEqual(calls, ['10,20'], 'built once for that chain');
assert.equal(v.getLeveledBase([10, 30]), 0xff000802, 'a chain the server drew again is built again');
assert.equal(v.getLeveledBase([10, 99]), 0, 'a chain this game cannot build gives no base');
v.getLeveledBase([10, 99]);
v.getLeveledBase([10, 99]);
assert.deepEqual(calls, ['10,20', '10,30', '10,99'], 'a failed chain is not evaluated again');
assert.equal(logged.length, 1, 'and is logged once');
console.log('PASS getLeveledBase builds each chain the server sends once');
