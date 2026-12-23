'use strict';
// misc/thornswood/test-linux-build-keeps.js
//
// Thornswood's Linux build keeps what it compiled for the next one, and only
// a push may save it (.github/workflows/thornswood-pr-linux.yml, WHAT IS KEPT
// BETWEEN BUILDS, Thornswood #9951).
//
// WHAT FAILS.
//   - the Linux build not asking for it, so every run compiles everything;
//   - upstream's callers of linux-build-base.yml getting it unasked;
//   - a cache restored after the configure or the build that would read it, or
//     saved before the tests have passed;
//   - a cache saved by anything but a push;
//   - a cache saved at another path than it is restored to, or under a key the
//     restore does not look for, so no build ever finds it;
//   - ccache downloaded and not held to a sha256, or not told which build image
//     an object was compiled in;
//   - thornswood-prune-caches.yml not run after the Linux build, or not knowing
//     its keys, so replaced caches fill the repository's 10 GB.
//
// Read only: node misc/thornswood/test-linux-build-keeps.js
const fs = require('fs');
const path = require('path');
const { readYaml, canRun } = require('./test-pull-request-writes.js');

let pass = 0, fail = 0;
function yes(what, cond) {
  if (cond) { pass++; console.log('PASS  ' + what); } else { fail++; console.log('FAIL  ' + what); }
}
const dir = path.join(__dirname, '..', '..', '.github', 'workflows');
const load = n => readYaml(fs.readFileSync(path.join(dir, n), 'utf8'), n);

const linux = load('thornswood-pr-linux.yml').jobs.linux;
yes('the Linux build asks for its compiled files to be kept', linux.with.keep_compiled === true || linux.with.keep_compiled === 'true');

const base = load('linux-build-base.yml');
const def = base.on.workflow_call.inputs.keep_compiled.default;
yes('no other caller gets it unasked', def === false || def === 'false');

const steps = base.jobs['linux-build-base'].steps;
const at = n => steps.findIndex(s => s.name === n);
const bare = c => String(c || '').replace(/^\$\{\{\s*|\s*\}\}$/g, '');
const uses = kind => steps.filter(s => String(s.uses || '').startsWith('actions/cache/' + kind + '@'));
const restores = uses('restore'), saves = uses('save');
yes('two caches are restored and two saved', restores.length === 2 && saves.length === 2 && !steps.some(s => /^actions\/cache@/.test(s.uses || '')));
yes('  all of them only when asked', [...restores, ...saves].every(s => /^inputs\.keep_compiled\b/.test(bare(s.if))));
yes('  restored before the configure', restores.every(s => steps.indexOf(s) < at('Prepare') && at('Prepare') < at('CMake Configure')));
yes('  saved after the tests, and only when they passed', saves.every(s => steps.indexOf(s) > at('Test') && !/always\(\)|failure\(\)|cancelled\(\)/.test(s.if)));
yes('  saved by a push only', saves.every(s => canRun(s.if, ['push']) && !canRun(s.if, ['pull_request', 'pull_request_target', 'merge_group', 'workflow_dispatch'])));
for (const r of restores) {
  const s = saves.find(x => x.with.path === r.with.path);
  yes('  ' + r.with.path + ' is saved where it is restored', !!s);
  const start = r.with['restore-keys'];
  const name = steps.find(x => x.id === 'vcpkg_abis');
  const key = s && /steps\.vcpkg_abis\.outputs\.key/.test(s.with.key) ? name.env.KEY_START : s && s.with.key;
  yes('  and its key starts as the restore looks for', !!key && key.startsWith(start) && start.includes('${{ inputs.base_system }}'));
}

const get = steps[at('Get ccache')] || {};
yes('ccache is held to a sha256 before it is unpacked', /^[0-9a-f]{64}$/.test((get.env || {}).CCACHE_SHA256) && /sha256sum -c -[\s\S]*tar -xJf/.test(get.run));
yes('  and an object belongs to the image it was compiled in', /CCACHE_COMPILERCHECK=string:\$BASE_IMAGE_DIGEST/.test(get.run) && /BASE_IMAGE_DIGEST=/.test(steps[at('Get/build image to use for building & testing')].run) && at('Get ccache') > at('Get/build image to use for building & testing'));
yes('  and the configure and the build both run with it', /\$CCACHE_RUN_ARGS[\s\S]*\$CCACHE_CMAKE_ARGS/.test(steps[at('CMake Configure')].run) && /\$CCACHE_RUN_ARGS -v[\s\S]*--build/.test(steps[at('Build')].run));

const prune = load('thornswood-prune-caches.yml');
yes('the prune runs after the Linux build', prune.on.workflow_run.workflows.includes(load('thornswood-pr-linux.yml').name));
const text = prune.jobs.prune.steps.map(s => s.run || '').join('\n');
const kinds = [...text.matchAll(/Prefix = '([^']+)'; Shape = '([^']+)'/g)].map(m => ({ prefix: m[1], shape: new RegExp(m[2]) }));
const sys = linux.with.base_system;
for (const key of ['ccache-linux-' + sys + '-' + 'a'.repeat(40), 'vcpkg-installed-linux-' + sys + '-abis-' + 'b'.repeat(64)]) {
  const k = kinds.filter(x => key.startsWith(x.prefix));
  yes('  and knows ' + key.replace(/[ab]{40,}$/, '<hash>'), k.length === 1 && k[0].shape.test(key));
}

console.log('');
console.log(pass + ' passed, ' + fail + ' failed');
process.exitCode = fail ? 1 : 0;
