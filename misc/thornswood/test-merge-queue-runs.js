'use strict';
// misc/thornswood/test-merge-queue-runs.js
//
// The checks thornswood/engine-changes' ruleset requires run in its merge
// queue, and what runs there writes nothing the shipped engine is built from.
// What build-pr hands the push from there is test-queue-build.js's.
//
// WHY. Thornswood #8224. Fork pull requests 263 and 264 sat green with
// auto-merge on from 11:49 PM UTC on 6 Dec 2026 until they were merged by
// hand at 2:21 AM, and GitHub never tried to merge them. The branch now lands
// through a merge queue (Thornswood's records/github-repo-settings.json), as
// Thornswood's main does. The queue merges an entry only once every required
// check has passed on its merge_group run, and a required check that never
// runs there holds the entry until the queue's time runs out, then drops it,
// so nothing merges at all. The ruleset requires three jobs: build-pr and
// save-directory-linux in thornswood-pr-windows.yml, and "Release note" in
// thornswood-pr-body.yml (Thornswood's tests/test-8224-fork-merge-queue.js
// holds the record to the same three).
//
// WHAT FAILS.
//   - either workflow not started by merge_group's checks_requested;
//   - a required job whose `if` a merge_group event cannot meet;
//   - the push build (build), which writes the library cache, signs and
//     keeps the engine Thornswood records, able to run in the queue;
//   - client-view-tests, which no rule requires, run in the queue too;
//   - build-pr allowed longer than 135 minutes, which the queue's own wait
//     for a check (150, in Thornswood's record) must stay above;
//   - build-pr in the queue without its first step asking whether the queue
//     still holds the group (Thornswood #8906), or keeping its artifact;
//   - the Release note check not reading the pull request the queue's branch
//     names, or reading its number wrong when the base branch's name holds a
//     slash, as thornswood/engine-changes does.
// The read of each workflow is test-pull-request-writes.js's, which holds the
// queue's jobs to that test's rules beside a pull request's.
//
// Read only. Run from anywhere: node misc/thornswood/test-merge-queue-runs.js
const fs = require('fs');
const path = require('path');
const { readYaml, triggers, canRun } = require('./test-pull-request-writes.js');

const ROOT = path.join(__dirname, '..', '..');
let pass = 0, fail = 0;
function yes(what, cond) {
  if (cond) { pass++; console.log('PASS  ' + what); } else { fail++; console.log('FAIL  ' + what); }
}
function load(name) {
  const file = path.join(ROOT, '.github', 'workflows', name);
  try {
    return readYaml(fs.readFileSync(file, 'utf8'), name);
  } catch (e) {
    yes(name + ' can be read (' + e.message + ')', false);
    return null;
  }
}
const isObj = v => v !== null && typeof v === 'object' && !Array.isArray(v);

// Whether the workflow's merge_group trigger asks for checks_requested, the
// only type GitHub sends: a merge_group with no types takes it as well.
function queued(wf) {
  if (!wf || !triggers(wf.on).includes('merge_group')) return false;
  const mg = isObj(wf.on) ? wf.on.merge_group : null;
  if (!isObj(mg) || mg.types === undefined) return true;
  const t = Array.isArray(mg.types) ? mg.types : [mg.types];
  return t.includes('checks_requested');
}

// Whether a job's `if` keeps it off a merge_group run: false, an
// event_name == test that names another event, or event_name != 'merge_group'.
function offQueue(cond) {
  if (cond === undefined || cond === null) return false;
  let s = String(cond).trim();
  const m = /^\$\{\{([\s\S]*)\}\}$/.exec(s);
  if (m) s = m[1].trim();
  if (/^github\.event_name\s*!=\s*(['"])merge_group\1$/.test(s)) return true;
  return !canRun(s, ['merge_group']);
}

// --- thornswood-pr-windows.yml -------------------------------------------
const win = load('thornswood-pr-windows.yml');
yes('thornswood-pr-windows.yml runs on merge_group checks_requested', queued(win));
const jobs = (win && isObj(win.jobs)) ? win.jobs : {};
for (const id of ['build-pr', 'save-directory-linux']) {
  yes('  ' + id + ' (required) is a job there', isObj(jobs[id]));
  yes('  ' + id + ' can run on a merge_group event', isObj(jobs[id]) && !offQueue(jobs[id].if));
}
yes('  build (the push build, which writes and signs) cannot run in the queue',
  isObj(jobs.build) && offQueue(jobs.build.if) && !canRun(jobs.build.if, ['merge_group']));
yes('  client-view-tests (no rule requires it) does not run in the queue',
  isObj(jobs['client-view-tests']) && offQueue(jobs['client-view-tests'].if));
const steps = (isObj(jobs['build-pr']) && Array.isArray(jobs['build-pr'].steps)) ? jobs['build-pr'].steps : [];
const first = steps[0] || {};
yes('  build-pr\'s first step asks whether the queue still holds the group (Thornswood 8906)',
  /merge_group/.test(String(first.if || '')) && /ls-remote --exit-code/.test(String(first.run || '')) &&
  /merge_group\.head_ref/.test(JSON.stringify(first.env || {})));
yes('    and stops only on git\'s "no such ref" (2), not on a failed read',
  /\$code -eq 2\)[^\n]*exit 1/.test(String(first.run || '')) && /so the build goes on"\s*\n\s*exit 0/.test(String(first.run || '')));
const keep = steps.find(s => isObj(s) && s.name === 'Keep the build Thornswood records');
yes('  build-pr keeps no thornswood-engine-<commit> from the queue, only what it hands to the push (test-queue-build.js)', !!keep && offQueue(keep.if));
yes('  build-pr may run no longer than 135 minutes, which the queue waits beyond (Thornswood\'s record, 150)',
  isObj(jobs['build-pr']) && Number(jobs['build-pr']['timeout-minutes']) > 0 && Number(jobs['build-pr']['timeout-minutes']) <= 135);
const perms = (isObj(jobs['build-pr']) && jobs['build-pr'].permissions) || {};
yes('  build-pr in the queue reads packages and writes none', perms.packages === 'read');

// --- thornswood-pr-body.yml ----------------------------------------------
const body = load('thornswood-pr-body.yml');
yes('thornswood-pr-body.yml runs on merge_group checks_requested', queued(body));
const bj = (body && isObj(body.jobs)) ? body.jobs : {};
const noteId = Object.keys(bj).find(k => isObj(bj[k]) && bj[k].name === 'Release note');
yes('  its job "Release note" (required) can run on a merge_group event', !!noteId && !offQueue(bj[noteId].if));
const noteSteps = (noteId && Array.isArray(bj[noteId].steps)) ? bj[noteId].steps : [];
const check = noteSteps.find(s => isObj(s) && /thornswood-notes\.dll/.test(String(s.run || ''))) || {};
yes('  the check is handed the queue\'s branch', /merge_group\.head_ref/.test(String((check.env || {}).QUEUE_REF || '')));
const run = String(check.run || '');
const pat = /-notmatch '([^']+)'/.exec(run);
yes('  the check reads the pull request the queue\'s branch names', /GITHUB_EVENT_NAME -eq 'merge_group'/.test(run) && !!pat && /pulls\/\$num/.test(run));
if (pat) {
  // PowerShell's and JavaScript's regex read this pattern alike: no
  // lookbehind, named group or inline option in it.
  const re = new RegExp(pat[1]);
  const sha = 'c0ffee'.padEnd(40, '0');
  const read = r => { const m = re.exec(r); return m ? m[2] : null; };
  yes('    refs/heads/gh-readonly-queue/thornswood/engine-changes/pr-263-<commit> is #263',
    read('refs/heads/gh-readonly-queue/thornswood/engine-changes/pr-263-' + sha) === '263');
  yes('    gh-readonly-queue/thornswood/engine-changes/pr-1264-<commit> is #1264',
    read('gh-readonly-queue/thornswood/engine-changes/pr-1264-' + sha) === '1264');
  yes('    a branch with no commit after the number names nothing',
    read('refs/heads/gh-readonly-queue/thornswood/engine-changes/pr-263') === null);
  yes('    a branch outside the queue names nothing',
    read('refs/heads/thornswood/engine-changes') === null);
}

console.log('');
console.log(pass + ' passed, ' + fail + ' failed');
process.exit(fail ? 1 : 0);
