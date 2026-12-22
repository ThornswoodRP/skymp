'use strict';
// misc/thornswood/queue-build.js
//
// Finds the engine build the merge queue made of a commit that has now landed,
// and makes it the push's build, for thornswood-pr-windows.yml.
//
//   node misc/thornswood/queue-build.js find
//   node misc/thornswood/queue-build.js take <the queue's folder> <out folder>
//
// WHY. Thornswood #9948. The queue builds the merge commit the branch will
// get and moves the branch to exactly that commit, and the push then built it
// a second time: 51 of the 60 push builds up to 21 Dec 2026, about 13 minutes
// each on Windows. On 20 Dec the fork ran 739 workflow runs, and on 21 Dec
// GitHub paused its workflows for the scale of their use (Thornswood #9822).
// Three of those second builds also ended red on a commit whose first had
// passed. Now the push signs and keeps the queue's build.
//
// WHY THE QUEUE'S BUILD MAY BE THE ONE THORNSWOOD RECORDS, and a pull
// request's may not. It is of the same commit, so the same workflow file and
// the same scripts made it that the push would run. What a build takes from
// outside its commit is the caches. A pull request's run reads caches its own
// earlier runs saved, so a clean commit can carry what an earlier one left. A
// queue run reads the branch's caches, which only a push saves, and its own
// queue branch's, where no run saves anything. "find" asks GitHub whether that
// queue branch holds any cache, and takes nothing when it does.
//
// WHAT FIND HOLDS A BUILD TO. A merge_group run of thornswood-pr-windows.yml
// in this repository, on a queue branch of thornswood/engine-changes, of
// exactly this commit, whose job build-pr ended green and whose two artifacts
// are still kept: the build, and the compiler cache's store, which the push
// saves for the next build. The queue keeps neither when its libraries are not
// a set the cache holds, since only the push build may write the library cache
// (the workflow's THE LIBRARY CACHE). With nothing to take, or when GitHub
// does not answer, "find" says why and names no run, and the push builds the
// commit itself.
//
// WHAT TAKE HOLDS IT TO. fork-build.json must name this commit, repository
// and queue run, every file it names must be there with its sha256 and size,
// and nothing else may be. Then it is written again as this push's, with the
// queue's run under builtBy, and every file as it was. Anything not right
// stops the job.
const crypto = require('crypto');
const fs = require('fs');
const path = require('path');

const WORKFLOW = '.github/workflows/thornswood-pr-windows.yml';
const BRANCH = 'thornswood/engine-changes';
const QUEUE = 'gh-readonly-queue/' + BRANCH + '/';
const buildName = commit => 'thornswood-engine-queue-' + commit;
const storeName = commit => 'thornswood-ccache-queue-' + commit;

// The queue's build of commit: { run, why }, run null when there is none to
// take. get(path) answers the parsed JSON of a path under the repository's
// API address, or throws.
async function find(commit, repositoryId, get) {
  if (!/^[0-9a-f]{40}$/.test(commit)) throw new Error(`"${commit}" is not a full commit`);
  const list = await get(`actions/runs?event=merge_group&head_sha=${commit}&per_page=100`);
  const runs = (list.workflow_runs || []).filter(r =>
    r.event === 'merge_group' && r.head_sha === commit && r.path === WORKFLOW &&
    String((r.repository || {}).id) === String(repositoryId) &&
    String((r.head_repository || {}).id) === String(repositoryId) &&
    String(r.head_branch).startsWith(QUEUE)).sort((a, b) => b.id - a.id);
  if (!runs.length) return { run: null, why: `the merge queue has no build of ${commit}` };
  let why = '';
  for (const r of runs) {
    const jobs = ((await get(`actions/runs/${r.id}/jobs?per_page=100`)).jobs || []).filter(j => j.name === 'build-pr');
    if (jobs.length !== 1 || jobs[0].conclusion !== 'success') { why = `build-pr of the queue's run ${r.id} did not end green`; continue; }
    const arts = (await get(`actions/runs/${r.id}/artifacts?per_page=100`)).artifacts || [];
    const lacks = [buildName(commit), storeName(commit)].filter(n => arts.filter(a => a.name === n && !a.expired).length !== 1);
    if (lacks.length) { why = `the queue's run ${r.id} keeps no ${lacks.join(' and no ')}: its libraries were new, or its artifacts have expired`; continue; }
    const caches = await get(`actions/caches?ref=${encodeURIComponent('refs/heads/' + r.head_branch)}&per_page=100`);
    if (caches.total_count !== 0) { why = `the queue branch of run ${r.id} holds a cache, so what its build read is not only the branch's`; continue; }
    // It becomes a line of the job's output, so nothing but a number may.
    const run = Number(r.id);
    if (!Number.isSafeInteger(run) || run <= 0) throw new Error('GitHub gave a run whose id is not a number');
    return { run, why: `the merge queue built ${commit} in run ${run}` };
  }
  return { run: null, why };
}

const sha256 = file => crypto.createHash('sha256').update(fs.readFileSync(file)).digest('hex');

function walk(dir, base = dir, out = []) {
  for (const e of fs.readdirSync(dir, { withFileTypes: true })) {
    const p = path.join(dir, e.name);
    if (e.isDirectory()) walk(p, base, out); else out.push(path.relative(base, p).split(path.sep).join('/'));
  }
  return out;
}

// Why the folder is not the build that queue run made of commit, one sentence
// each; none when it is.
function problems(dir, manifest, want) {
  const why = [];
  if (manifest.commit !== want.commit) why.push(`fork-build.json names commit ${manifest.commit}, not ${want.commit}`);
  if (String(manifest.repositoryId) !== String(want.repositoryId)) why.push(`fork-build.json names repository id ${manifest.repositoryId}, not ${want.repositoryId}`);
  if (String(manifest.runId) !== String(want.queueRun)) why.push(`fork-build.json names run ${manifest.runId}, not ${want.queueRun}`);
  if (manifest.event !== 'merge_group' || !String(manifest.ref).startsWith('refs/heads/' + QUEUE)) {
    why.push(`fork-build.json is of a ${manifest.event} of ${manifest.ref}, not of the merge queue of ${BRANCH}`);
  }
  const files = manifest.files || {};
  if (!Object.keys(files).length) why.push('fork-build.json names no files');
  const there = new Set(walk(dir));
  there.delete('fork-build.json');
  for (const [rel, f] of Object.entries(files)) {
    if (!rel.startsWith('build/') || /(^|\/)\.\.?(\/|$)|[\\:]/.test(rel)) { why.push(`fork-build.json names ${rel}, which is not a path under build/`); continue; }
    if (!there.delete(rel)) { why.push(`${rel} is in fork-build.json and not in the artifact`); continue; }
    const p = path.join(dir, rel);
    if (sha256(p) !== f.sha256) why.push(`${rel} is not the file fork-build.json names (sha256)`);
    else if (fs.statSync(p).size !== f.bytes) why.push(`${rel} is not the size fork-build.json gives`);
  }
  for (const rel of there) why.push(`${rel} is in the artifact and fork-build.json does not name it`);
  return why;
}

// Puts the queue's build at dir into out as this push's. push is what this
// run is: { commit, repositoryId, repository, queueRun, ref, runId,
// runAttempt, runUrl }. Returns fork-build.json's sha256.
function take(dir, out, push) {
  if (push.ref !== 'refs/heads/' + BRANCH) throw new Error(`this is a push to ${push.ref}, not to ${BRANCH}`);
  const at = path.join(dir, 'fork-build.json');
  if (!fs.existsSync(at)) throw new Error('the queue\'s build has no fork-build.json, so nothing says what it is');
  const old = JSON.parse(fs.readFileSync(at, 'utf8'));
  const why = problems(dir, old, push);
  if (why.length) throw new Error('the queue\'s build is not the one asked for: ' + why.join('; '));
  if (fs.existsSync(out)) throw new Error(`${out} is there already`);
  const { event, ref, runId, runAttempt, runUrl, files, ...rest } = old;
  const manifest = {
    ...rest,
    repository: push.repository,
    event: 'push',
    ref: push.ref,
    runId: Number(push.runId),
    runAttempt: Number(push.runAttempt),
    runUrl: push.runUrl,
    // The run that compiled it: the merge queue's, of this same commit.
    builtBy: { event, ref, runId, runAttempt, runUrl },
    files,
  };
  fs.mkdirSync(out, { recursive: true });
  fs.cpSync(path.join(dir, 'build'), path.join(out, 'build'), { recursive: true });
  fs.writeFileSync(path.join(out, 'fork-build.json'), JSON.stringify(manifest, null, 2) + '\n');
  return sha256(path.join(out, 'fork-build.json'));
}

module.exports = { find, take, buildName, storeName };

async function main(argv, env) {
  const give = (k, v) => fs.appendFileSync(env.GITHUB_OUTPUT, `${k}=${v}\n`);
  if (argv[0] === 'find') {
    const get = async p => {
      const url = `${env.GITHUB_API_URL}/repos/${env.GITHUB_REPOSITORY}/${p}`;
      const r = await fetch(url, { headers: { Authorization: `Bearer ${env.GH_TOKEN}`, Accept: 'application/vnd.github+json', 'X-GitHub-Api-Version': '2022-11-28' } });
      if (!r.ok) throw new Error(`GitHub answered ${r.status} for ${p}`);
      return r.json();
    };
    let got;
    try {
      got = await find(env.GITHUB_SHA, env.GITHUB_REPOSITORY_ID, get);
    } catch (e) {
      console.log(`::warning::could not look for the merge queue's build: ${e.message}`);
      got = { run: null, why: 'the look for the merge queue\'s build failed' };
    }
    give('run', got.run === null ? '' : got.run);
    console.log(got.why + (got.run === null ? ', so this push builds it' : '; this push signs and keeps that build'));
    return 0;
  }
  if (argv[0] === 'take' && argv.length === 3) {
    try {
      const sum = take(argv[1], argv[2], {
        commit: env.GITHUB_SHA, repository: env.GITHUB_REPOSITORY, repositoryId: env.GITHUB_REPOSITORY_ID,
        queueRun: env.QUEUE_RUN, ref: env.GITHUB_REF, runId: env.GITHUB_RUN_ID, runAttempt: env.GITHUB_RUN_ATTEMPT,
        runUrl: `${env.GITHUB_SERVER_URL}/${env.GITHUB_REPOSITORY}/actions/runs/${env.GITHUB_RUN_ID}`,
      });
      give('dir', argv[2]);
      give('forkbuild', 'sha256:' + sum);
      console.log(`the queue's build of ${env.GITHUB_SHA} (run ${env.QUEUE_RUN}) is this push's, fork-build.json sha256 ${sum}`);
      return 0;
    } catch (e) {
      console.log(`::error::${e.message}`);
      return 1;
    }
  }
  console.log('usage: queue-build.js find | take <the queue\'s folder> <out folder>');
  return 1;
}

if (require.main === module) main(process.argv.slice(2), process.env).then(c => { process.exitCode = c; });
