'use strict';
// misc/thornswood/test-queue-build.js
//
// A push of thornswood/engine-changes takes the build the merge queue made of
// the same commit, and only that build (misc/thornswood/queue-build.js,
// Thornswood #9948).
//
// WHAT FAILS.
//   - find naming a run that is not a green merge_group build of exactly this
//     commit, by this workflow, in this repository, on a queue branch of
//     thornswood/engine-changes, with both artifacts kept, or one whose queue
//     branch holds a cache;
//   - find failing the push, not leaving it to build, when GitHub errors;
//   - take passing a build with a file changed, missing, added or named
//     outside build/, or of another commit, run, repository or event;
//   - take writing a fork-build.json that is not this push's in every field
//     Thornswood holds it to (ForkEngineBuild.ps1 there), or whose file list
//     is not the queue's word for word;
//   - the workflow building a commit twice, or not at all, handing over or
//     asking for other names than these, saving the compiler cache at another
//     path or key than build does, or handing over a build whose libraries the
//     cache does not hold.
//
// Read only apart from its own temp folder. No network: a stand-in answers.
//     node misc/thornswood/test-queue-build.js
const cp = require('child_process');
const crypto = require('crypto');
const fs = require('fs');
const os = require('os');
const path = require('path');
const { find, take, buildName, storeName } = require('./queue-build.js');
const { readYaml, canRun } = require('./test-pull-request-writes.js');

let pass = 0, fail = 0;
function yes(what, cond) {
  if (cond) { pass++; console.log('PASS  ' + what); } else { fail++; console.log('FAIL  ' + what); }
}
const COMMIT = 'c0ffee'.padEnd(40, '0');
const ID = 1375283516;
const HEAD = 'gh-readonly-queue/thornswood/engine-changes/pr-9-' + 'a'.repeat(40);

// What GitHub would answer for one good queue build, changed by the case.
function stand(change = {}) {
  const run = { id: 77, event: 'merge_group', head_sha: COMMIT, head_branch: HEAD, path: '.github/workflows/thornswood-pr-windows.yml', repository: { id: ID }, head_repository: { id: ID }, html_url: 'https://example.invalid/77', ...change.run };
  const jobs = change.jobs || [{ name: 'save-directory-linux', conclusion: 'success' }, { name: 'build-pr', conclusion: 'success' }];
  const artifacts = change.artifacts || [{ name: buildName(COMMIT), expired: false }, { name: storeName(COMMIT), expired: false }];
  const asked = [];
  const get = async p => {
    asked.push(p);
    if (p.startsWith('actions/runs?')) return { workflow_runs: change.none ? [] : [run] };
    if (p.startsWith('actions/runs/77/jobs')) return { jobs };
    if (p.startsWith('actions/runs/77/artifacts')) return { artifacts };
    if (p.startsWith('actions/caches?')) return change.caches || { total_count: 0 };
    throw new Error('nothing answers ' + p);
  };
  get.asked = asked;
  return get;
}

async function finding() {
  const good = stand();
  const got = await find(COMMIT, ID, good);
  yes('a green queue build of the commit is found', got.run === 77);
  yes('  asked for by commit and event', good.asked[0].includes('head_sha=' + COMMIT) && good.asked[0].includes('event=merge_group'));
  yes('  and the caches asked for are the queue branch\'s', good.asked.some(p => p.includes('ref=' + encodeURIComponent('refs/heads/' + HEAD))));
  const no = async (what, change) => {
    const g = await find(COMMIT, ID, stand(change));
    yes(what + ' is not taken, and it says why', g.run === null && g.why.length > 0);
  };
  await no('a commit the queue never built', { none: true });
  await no('a build of another commit', { run: { head_sha: 'b'.repeat(40) } });
  await no('a pull request\'s build', { run: { event: 'pull_request' } });
  await no('another workflow\'s run', { run: { path: '.github/workflows/other.yml' } });
  await no('another repository\'s run', { run: { repository: { id: 1 } } });
  await no('a run from another repository\'s branch', { run: { head_repository: { id: 1 } } });
  await no('a branch that is not the queue\'s', { run: { head_branch: 'claude/x' } });
  await no('another branch\'s queue', { run: { head_branch: 'gh-readonly-queue/main/pr-9-' + 'a'.repeat(40) } });
  await no('a red build', { jobs: [{ name: 'build-pr', conclusion: 'failure' }] });
  await no('a build still running', { jobs: [{ name: 'build-pr', conclusion: null }] });
  await no('a build whose libraries were new (nothing handed over)', { artifacts: [] });
  await no('a build with no compiler cache store', { artifacts: [{ name: buildName(COMMIT), expired: false }] });
  await no('an expired build', { artifacts: [{ name: buildName(COMMIT), expired: true }, { name: storeName(COMMIT), expired: false }] });
  await no('a queue branch that holds a cache', { caches: { total_count: 1 } });
  await no('an answer about its caches that does not count them', { caches: {} });
  let odd = '';
  try { await find(COMMIT, ID, async p => {
    const a = await stand()(p.replace('77\nx=1', '77'));
    if (a.workflow_runs) a.workflow_runs[0].id = '77\nx=1';
    return a;
  }); } catch (e) { odd = e.message; }
  yes('a run id that is not a number never reaches the job\'s output', /not a number/.test(odd));
  let threw = false;
  try { await find('main', ID, stand()); } catch { threw = true; }
  yes('a name that is not a full commit is refused', threw);
}

const sha = b => crypto.createHash('sha256').update(b).digest('hex');

function taking(work) {
  const push = { commit: COMMIT, repositoryId: String(ID), repository: 'ThornswoodRP/skymp', queueRun: '77', ref: 'refs/heads/thornswood/engine-changes', runId: '88', runAttempt: '1', runUrl: 'https://example.invalid/88' };
  let n = 0;
  const made = (change = () => {}) => {
    const dir = path.join(work, 'q' + (++n));
    const files = {};
    for (const [rel, text] of [['build/dist/server/scam_native.node', 'native'], ['build/dist/server/.env.example', 'dot'], ['build/licences/licences.json', '{}']]) {
      fs.mkdirSync(path.dirname(path.join(dir, rel)), { recursive: true });
      fs.writeFileSync(path.join(dir, rel), text);
      files[rel] = { sha256: sha(text), bytes: text.length, lastWriteUtc: '2026-12-21T22:01:02.1234500Z' };
    }
    const m = { _note: 'note', repository: 'ThornswoodRP/skymp', repositoryId: ID, event: 'merge_group', ref: 'refs/heads/' + HEAD, commit: COMMIT, runId: 77, runAttempt: 2, runUrl: 'https://example.invalid/77', files };
    change(m, dir);
    fs.writeFileSync(path.join(dir, 'fork-build.json'), JSON.stringify(m));
    return { dir, m, out: path.join(work, 'o' + n) };
  };
  const good = made();
  const sum = take(good.dir, good.out, push);
  const text = fs.readFileSync(path.join(good.out, 'fork-build.json'));
  const m = JSON.parse(text);
  yes('the queue\'s build is taken, and its fork-build.json\'s sha256 is the one given', sum === sha(text));
  yes('  as a push to the branch by this run', m.event === 'push' && m.ref === push.ref && m.runId === 88 && m.runAttempt === 1 && m.runUrl === push.runUrl && m.commit === COMMIT && m.repositoryId === ID);
  yes('  with the queue\'s run under builtBy', m.builtBy.event === 'merge_group' && m.builtBy.runId === 77 && m.builtBy.runAttempt === 2 && m.builtBy.ref === 'refs/heads/' + HEAD);
  yes('  and the file list word for word, times and all', JSON.stringify(m.files) === JSON.stringify(good.m.files));
  yes('  and every file as it was, one that starts with a dot too', Object.entries(m.files).every(([rel, f]) => sha(fs.readFileSync(path.join(good.out, rel))) === f.sha256));
  const no = (what, change, why, p = push) => {
    const c = made(change);
    let said = '';
    try { take(c.dir, c.out, p); } catch (e) { said = e.message; }
    yes(what + ' stops it, and nothing is put out', why.test(said) && !fs.existsSync(c.out));
  };
  no('a changed file', (x, d) => fs.writeFileSync(path.join(d, 'build/dist/server/scam_native.node'), 'nativf'), /not the file/);
  no('a missing file', (x, d) => fs.rmSync(path.join(d, 'build/licences/licences.json')), /not in the artifact/);
  no('a file nobody named', (x, d) => fs.writeFileSync(path.join(d, 'build/extra.dll'), 'x'), /does not name it/);
  no('a path outside build/', x => { x.files['build/../x'] = { sha256: '0', bytes: 0 }; }, /not a path under build/);
  no('a build that names no files', (x, d) => { x.files = {}; fs.rmSync(path.join(d, 'build'), { recursive: true }); }, /names no files/);
  no('another commit', x => { x.commit = 'b'.repeat(40); }, /names commit/);
  no('another run', x => { x.runId = 78; }, /names run/);
  no('another repository', x => { x.repositoryId = 1; }, /repository id/);
  no('a pull request\'s build', x => { x.event = 'pull_request'; x.ref = 'refs/pull/9/merge'; }, /not of the merge queue/);
  no('a push to another branch', () => {}, /not to thornswood/, { ...push, ref: 'refs/heads/main' });

  // The command lines the workflow runs.
  const outFile = path.join(work, 'output');
  const env = { ...process.env, GITHUB_OUTPUT: outFile, GITHUB_SHA: COMMIT, GITHUB_REPOSITORY: 'ThornswoodRP/skymp', GITHUB_REPOSITORY_ID: String(ID), GITHUB_REF: push.ref, GITHUB_RUN_ID: '88', GITHUB_RUN_ATTEMPT: '1', GITHUB_SERVER_URL: 'https://example.invalid', QUEUE_RUN: '77' };
  const cli = (args, more = {}) => {
    fs.writeFileSync(outFile, '');
    const r = cp.spawnSync(process.execPath, [path.join(__dirname, 'queue-build.js'), ...args], { env: { ...env, ...more }, encoding: 'utf8' });
    return { code: r.status, log: r.stdout, out: fs.readFileSync(outFile, 'utf8') };
  };
  const c = made();
  const ok = cli(['take', c.dir, c.out]);
  yes('take gives the folder and the sum to sign', ok.code === 0 && ok.out.includes('dir=' + c.out + '\n') && /forkbuild=sha256:[0-9a-f]{64}\n/.test(ok.out));
  const bad = made(x => { x.runId = 1; });
  yes('take ends red on a build that is not the one asked for', cli(['take', bad.dir, bad.out]).code === 1);
  // A closed port: nothing answers.
  const dead = cli(['find'], { GITHUB_API_URL: 'http://127.0.0.1:1', GH_TOKEN: 'x' });
  yes('find that cannot ask GitHub warns, names no run and leaves the push to build', dead.code === 0 && dead.out === 'run=\n' && dead.log.includes('::warning::'));
}

function workflow() {
  const name = 'thornswood-pr-windows.yml';
  const jobs = readYaml(fs.readFileSync(path.join(__dirname, '..', '..', '.github', 'workflows', name), 'utf8'), name).jobs;
  const { 'build-pr': pr, 'queue-build': look, 'keep-queue-build': keep, build } = jobs;
  const flat = s => String(s).replace(/\s+/g, ' ').trim();
  yes('a push looks for the queue\'s build first', flat(look.if) === "github.event_name == 'push'" && look.steps.some(s => /queue-build\.js find/.test(s.run || '')) && /steps\.find\.outputs\.run/.test(look.outputs.run));
  yes('  then keeps it when there is one', keep.needs === 'queue-build' && flat(keep.if) === "github.event_name == 'push' && needs.queue-build.outputs.run != ''");
  yes('  or builds the commit when there is none, never both', build.needs === 'queue-build' && flat(build.if) === "github.event_name == 'push' && needs.queue-build.outputs.run == ''");
  yes('  and none of the three runs for a pull request or in the queue', [look, keep, build].every(j => !canRun(j.if, ['pull_request', 'pull_request_target', 'merge_group'])));
  yes('  and the look writes nothing', Object.values(look.permissions).every(v => v === 'read'));
  const step = (j, n) => j.steps.find(s => s.name === n) || {};
  const up = ['Hand the build to the push', 'Hand the compiled objects to the push'].map(n => step(pr, n));
  yes('the queue hands over the two artifacts find asks for', [buildName, storeName].every((f, i) => (up[i].with || {}).name === f('${{ github.sha }}')));
  yes('  only from the queue, and only when the cache holds its libraries', [...up, step(pr, 'Pack the compiled objects for the push')].every(s => flat(s.if) === "github.event_name == 'merge_group' && steps.vcpkg-abis.outputs.save == 'false'"));
  yes('  which it asks there', canRun(step(pr, 'Name the installed libraries').if, ['merge_group']));
  yes('  after the unit tests and the server tests', pr.steps.indexOf(up[0]) > pr.steps.findIndex(s => /test-server-addon\.js/.test(s.run || '')) && pr.steps.indexOf(up[0]) > pr.steps.findIndex(s => s.uses === './.github/actions/pr_base'));
  const down = keep.steps.filter(s => /^actions\/download-artifact@/.test(s.uses || ''));
  yes('the push takes those two, from the run find named', down.length === 2 && [buildName, storeName].every(f => down.some(s => s.with.name === f('${{ github.sha }}') && s.with['run-id'] === '${{ needs.queue-build.outputs.run }}')));
  const cacheOf = j => { const w = step(j, 'Keep the compiled objects').with || {}; return w.path + '|' + w.key; };
  yes('  and saves the compiler cache as build does: same path, key and system', cacheOf(keep) === cacheOf(build) && cacheOf(keep) !== 'undefined|undefined' && keep['runs-on'] === build['runs-on']);
  const kept = step(keep, 'Keep the build Thornswood records').with || {};
  yes('  and keeps thornswood-engine-<commit> for 90 days', kept.name === (step(build, 'Keep the build Thornswood records').with || {}).name && String(kept['retention-days']) === '90');
  yes('  and pushes the package and signs it', /Push-EnginePackage\.ps1/.test(step(keep, 'Keep the build as a package').run || '') && /outputs\.forkbuild/.test((step(keep, 'Sign what the build is').with || {})['subject-digest'] || ''));
}

(async () => {
  const work = fs.mkdtempSync(path.join(os.tmpdir(), 'queue-build-'));
  try {
    await finding();
    taking(work);
    workflow();
  } finally {
    fs.rmSync(work, { recursive: true, force: true });
  }
  console.log('');
  console.log(pass + ' passed, ' + fail + ' failed');
  process.exitCode = fail ? 1 : 0;
})();
