'use strict';

const assert = require('node:assert/strict');
const { spawnSync } = require('node:child_process');
const fs = require('node:fs');
const os = require('node:os');
const path = require('node:path');

const script = path.resolve(__dirname, '../../thornswood/Sync-Upstream.ps1');
const root = fs.mkdtempSync(path.join(os.tmpdir(), 'upstream-sync-'));
const upstream = path.join(root, 'upstream');
const fork = path.join(root, 'fork');
const work = path.join(root, 'work');
const record = path.join(root, 'upstream-not-taken.json');

function run(bin, args, cwd, env = process.env) {
  const result = spawnSync(bin, args, { cwd, env, encoding: 'utf8' });
  if (result.error) throw result.error;
  return { code: result.status, out: result.stdout + result.stderr };
}
function git(cwd, ...args) {
  const r = run('git', args, cwd);
  assert.equal(r.code, 0, r.out);
  return r.out.trim();
}
function commit(dir, name, text) {
  fs.writeFileSync(path.join(dir, name), text + '\n');
  git(dir, 'add', name);
  git(dir, '-c', 'user.name=Fixture', '-c', 'user.email=fixture@example.invalid', 'commit', '-qm', 'Write ' + name);
  return git(dir, 'rev-parse', 'HEAD');
}
function sync() {
  return run(process.env.PWSH || 'pwsh', ['-NoProfile', '-File', script,
    '-Upstream', upstream, '-Base', 'engine', '-NoPush'], work,
  { ...process.env, THORNSWOOD_UPSTREAM_DECLINE_FILE: record });
}

try {
  git(root, 'init', '-qb', 'main', upstream);
  commit(upstream, 'runtime.txt', '1.6.1170');
  fs.mkdirSync(path.join(upstream, '.github', 'workflows'), { recursive: true });
  commit(upstream, '.github/workflows/fixture.yml', '# Local fixture, never run');
  git(root, 'clone', '-q', upstream, fork);
  git(fork, 'switch', '-qc', 'engine');
  const base = commit(fork, 'renderer.txt', 'Thornswood loading cover');
  git(root, 'clone', '-q', fork, work);
  const declined = commit(upstream, 'runtime.txt', '1.7.104');
  fs.writeFileSync(record, JSON.stringify({ commits: [{ sha: declined }] }));

  const onlyDeclined = sync();
  assert.equal(onlyDeclined.code, 0, onlyDeclined.out);
  assert.match(onlyDeclined.out, /nothing to bring in/i);
  assert.equal(git(work, 'rev-parse', 'HEAD'), base);
  console.log('PASS a recorded decline alone offers no pull request');

  const later = commit(upstream, 'compatible.txt', 'A fix independent of the runtime');
  const offer = sync();
  assert.equal(offer.code, 0, offer.out);
  assert.match(offer.out, /not pushed \(-NoPush\)/);
  assert.equal(git(work, 'show', 'HEAD:runtime.txt'), '1.6.1170');
  assert.equal(git(work, 'show', 'HEAD:renderer.txt'), 'Thornswood loading cover');
  assert.equal(git(work, 'show', 'HEAD:compatible.txt'), 'A fix independent of the runtime');
  git(work, 'merge-base', '--is-ancestor', later, 'HEAD');
  assert.equal(git(work, 'rev-parse', 'HEAD^2'), later);
  console.log('PASS a later compatible fix is offered with upstream ancestry and the supported runtime');

  fs.writeFileSync(record, '{"wrongKey":[]}');
  const invalid = sync();
  assert.equal(invalid.code, 1, invalid.out);
  assert.match(invalid.out, /decline record/i);
  assert.equal(git(work, 'show', 'HEAD:runtime.txt'), '1.6.1170');
  console.log('PASS a malformed decline record stops before merging');
} finally {
  fs.rmSync(root, { recursive: true, force: true });
}
