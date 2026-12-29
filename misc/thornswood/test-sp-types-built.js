'use strict';
// misc/thornswood/test-sp-types-built.js
//
// skyrimPlatform.ts is what skyrim-platform/tools/ts_converter/index.js
// builds from Definitions.txt and FunctionsDump.txt. This builds it into a
// scratch file and fails when the tracked file differs, naming the first
// line that does.
//
// WHY. Thornswood #10513, 28 Dec 2026. 71 declarations (setShotTarget,
// getCurrentMount, the trapHit and arrowLanded events, loadGame's newer
// arguments and more) had been written into the generated file and never
// into its two sources, so running the builder would have deleted them.
// linter-config.json describes this comparison ("SP Types"), but no
// workflow ran it, so nothing failed.
//
// Read only: the scratch file is removed.
const fs = require('fs');
const os = require('os');
const path = require('path');
const cp = require('child_process');

const ROOT = path.join(__dirname, '..', '..');
const TRACKED = path.join(ROOT, 'skyrim-platform/src/platform_se/codegen/convert-files/skyrimPlatform.ts');
const BUILDER = path.join(ROOT, 'skyrim-platform/tools/ts_converter/index.js');
let pass = 0, fail = 0;
function yes(what, cond, why) {
  if (cond) { pass++; console.log('PASS  ' + what); }
  else { fail++; console.log('FAIL  ' + what + (why ? '\n      ' + why : '')); }
}

const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'sp-types-'));
const built = path.join(dir, 'skyrimPlatform.ts');
try {
  const before = fs.readFileSync(TRACKED, 'utf8');
  const r = cp.spawnSync(process.execPath, [BUILDER, built], { encoding: 'utf8' });
  yes('the builder runs', r.status === 0, (r.stderr || '').trim());
  yes('and leaves the tracked file as it was when given a path', fs.readFileSync(TRACKED, 'utf8') === before);
  if (r.status === 0) {
    const want = fs.readFileSync(built, 'utf8').split('\n');
    const have = before.split('\n');
    let at = 0;
    while (at < want.length && at < have.length && want[at] === have[at]) at++;
    const same = at === want.length && at === have.length;
    yes('the tracked skyrimPlatform.ts is what the builder writes from Definitions.txt and FunctionsDump.txt', same,
      same ? '' : 'first difference at line ' + (at + 1) + ':\n      tracked: ' + JSON.stringify(have[at]) +
        '\n      built:   ' + JSON.stringify(want[at]) +
        '\n      Put a declaration in Definitions.txt or FunctionsDump.txt, then run node skyrim-platform/tools/ts_converter/index.js.');
  }
} finally {
  fs.rmSync(dir, { recursive: true, force: true });
}
console.log('\n' + pass + ' passed, ' + fail + ' failed');
process.exit(fail ? 1 : 0);
