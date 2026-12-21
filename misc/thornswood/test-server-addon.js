'use strict';
// misc/thornswood/test-server-addon.js
//
// Runs the skymp5-server/tests that load the built server addon
// (scam_native.node), over the five masters the unit tests read, and fails
// when any of them fails.
//
// WHY. Thornswood #6971. These six were the server tests no workflow ran:
// they need the built addon and a load order of the game's masters, which
// the small job that runs misc/thornswood/run-js-tests.js does not have, so
// misc/thornswood/tests-off-ci.txt listed them as tests nobody's CI could
// run. The Windows build job has both: pr_base builds the addon into
// build\dist\server and restores Skyrim.esm, Update.esm, Dawnguard.esm,
// HearthFires.esm and Dragonborn.esm into skyrim_data_files for the unit
// tests (cmake/download_skyrim_data.cmake). This runs after it there.
//
//   node misc/thornswood/test-server-addon.js
//   node misc/thornswood/test-server-addon.js --addon <scam_native.node> --data <folder with the masters>
//   node misc/thornswood/test-server-addon.js --list
//
// What each test is given, as its own header says:
//   argv 2  the addon
//   argv 3  a file whose loadOrder is the masters, in the game's order, or
//           for localizedNames a folder to make its made-up plugins in
//   argv 4  godMode: a folder for its world; npcPreload: the mode, and it
//           runs once in each of its four
//
// Writes only its own folder beside the masters' folder, which it removes.
const fs = require('fs');
const path = require('path');
const cp = require('child_process');

const ROOT = path.join(__dirname, '..', '..');
const MASTERS = ['Skyrim.esm', 'Update.esm', 'Dawnguard.esm', 'HearthFires.esm', 'Dragonborn.esm'];
// Each test, with what it is given after the addon: 'order' is the load
// order file, 'folder' a folder of its own, anything else is passed as is.
const RUNS = [
  { test: 'skymp5-server/tests/actorKnowledge.js', args: ['order'] },
  { test: 'skymp5-server/tests/equipmentRepair.js', args: ['order'] },
  { test: 'skymp5-server/tests/godMode.js', args: ['order', 'folder'] },
  { test: 'skymp5-server/tests/inventoryReceipt.js', args: ['order'] },
  { test: 'skymp5-server/tests/localizedNames.js', args: ['folder'] },
  { test: 'skymp5-server/tests/manifestWhole.js', args: ['folder'] },
  { test: 'skymp5-server/tests/npcPreload.js', args: ['order', 'all'] },
  { test: 'skymp5-server/tests/npcPreload.js', args: ['order', 'disabled'] },
  { test: 'skymp5-server/tests/npcPreload.js', args: ['order', 'interior'] },
  { test: 'skymp5-server/tests/npcPreload.js', args: ['order', 'gates-off'] },
  { test: 'skymp5-server/tests/setInventoriesTogether.js', args: ['order'] },
];
// The tests this runs, so misc/thornswood/run-js-tests.js leaves them out.
const TESTS = [...new Set(RUNS.map(r => r.test))];

module.exports = { TESTS, RUNS, MASTERS };

if (require.main === module) {
  const argv = process.argv.slice(2);
  const opt = name => { const i = argv.indexOf(name); return i >= 0 ? argv[i + 1] : null; };
  if (argv.includes('--list')) { for (const t of TESTS) console.log(t); process.exit(0); }
  const addon = path.resolve(opt('--addon') || path.join(ROOT, 'build', 'dist', 'server', 'scam_native.node'));
  const data = path.resolve(opt('--data') || path.join(ROOT, 'skyrim_data_files'));

  // A build that made no addon, or restored no masters, is a failure here,
  // not a reason to pass: this step runs only where both are made.
  const missing = [addon].concat(MASTERS.map(m => path.join(data, m))).filter(f => !fs.existsSync(f));
  if (missing.length) {
    for (const f of missing) console.log('FAIL  not there: ' + f);
    console.log('');
    console.log('0 passed, ' + RUNS.length + ' failed');
    process.exit(1);
  }

  // The load order points into a game's Data folder, as on an installed
  // game: the masters, and the scripts folder the server lists when it
  // starts with that folder as its dataDir (npcPreload does). The masters'
  // own folder has no scripts folder, so the Data folder is made beside it, on the
  // same drive, with each master linked in, not copied (Skyrim.esm alone is
  // about 240 MB).
  const work = fs.mkdtempSync(path.join(path.dirname(data), 'tw-server-addon-'));
  let failed = 0;
  try {
    const gameData = path.join(work, 'Data');
    fs.mkdirSync(path.join(gameData, 'scripts'), { recursive: true });
    for (const m of MASTERS) fs.linkSync(path.join(data, m), path.join(gameData, m));
    const order = path.join(work, 'installed.json');
    fs.writeFileSync(order, JSON.stringify({ loadOrder: MASTERS.map(m => path.join(gameData, m)) }, null, 2));
    console.log('addon   ' + addon);
    console.log('masters ' + data + ' (' + MASTERS.join(', ') + '), linked into ' + gameData);
    console.log('');
    let n = 0;
    for (const r of RUNS) {
      const args = r.args.map(a => {
        if (a === 'order') return order;
        if (a === 'folder') { const d = path.join(work, 'run-' + (++n)); fs.mkdirSync(d); return d; }
        return a;
      });
      const shown = r.test + (r.args.length > 1 && !['order', 'folder'].includes(r.args[r.args.length - 1]) ? ' ' + r.args[r.args.length - 1] : '');
      const began = Date.now();
      const p = cp.spawnSync(process.execPath, [path.join(ROOT, r.test), addon].concat(args),
        { cwd: work, encoding: 'utf8', timeout: 600000 });
      const secs = ((Date.now() - began) / 1000).toFixed(1);
      const ok = p.status === 0 && !p.error;
      console.log((ok ? 'PASS  ' : 'FAIL  ') + shown + '  (' + secs + ' s)');
      if (/inventoryReceipt/.test(r.test)) for (const l of ((p.stdout || '') + (p.stderr || '')).split(/\r?\n/).slice(-20)) console.log('      | ' + l);
      if (!ok) {
        failed++;
        const said = ((p.stdout || '') + (p.stderr || '')).split(/\r?\n/);
        for (const l of said.slice(-40)) console.log('      ' + l);
        if (p.error) console.log('      ' + String(p.error.message || p.error));
        if (p.signal) console.log('      ended by ' + p.signal);
      }
    }
  } finally {
    fs.rmSync(work, { recursive: true, force: true });
  }
  console.log('');
  console.log((RUNS.length - failed) + ' passed, ' + failed + ' failed');
  process.exitCode = failed ? 1 : 0;
}
