'use strict';
// Thornswood #4624. The server writes data/manifest.json at start, and other
// programs read that file from disk on their own while it starts (the dev
// deploy's "What it is running" read, Check-Manifest.ps1 on the box). It was
// written in place: emptied, then filled, so a reader in that moment got an
// empty or cut-short manifest. It is now written whole, through the built
// addon's writeFileWhole export (WholeFileWrite.h), which needs no ScampServer
// because the manifest is written before the server makes one.
//
// Runs the real ts/manifestGen.ts with the built addon's writer while another
// node process reads the manifest as fast as it can, and fails on any read
// that is not a whole manifest. Then measures the same with an in-place write
// beside it, for the record; that number is printed, not checked.
//
//   node manifestWhole.js <scam_native.node> <existing folder for its files>
//
// misc/thornswood/test-server-addon.js runs it in the Windows build job, which
// has the built addon.
const fs = require('node:fs'), path = require('node:path'), cp = require('node:child_process');
const Module = require('node:module');
const ts = require('typescript');

let failed = 0;
function check(name, ok, detail) {
  console.log((ok ? 'PASS  ' : 'FAIL  ') + name + (ok || detail === undefined ? '' : '\n      ' + detail));
  if (!ok) failed++;
}

const addon = require(path.resolve(process.argv[2]));
const work = fs.mkdtempSync(path.join(path.resolve(process.argv[3]), 'manifest-whole-'));

function load(p) {
  const out = ts.transpileModule(fs.readFileSync(p, 'utf8'), {
    compilerOptions: { module: ts.ModuleKind.CommonJS, target: ts.ScriptTarget.ES2022, esModuleInterop: true },
  }).outputText;
  const m = new Module(p);
  m.filename = p;
  m.paths = Module._nodeModulePaths(path.dirname(p)).concat(Module._nodeModulePaths(__dirname));
  m._compile(out, p);
  return m.exports;
}

// A plugin header and a few bytes, so each file has its own size and crc32.
function plugin(i) {
  const b = Buffer.alloc(24 + (i % 7));
  b.write('TES4', 0, 'latin1');
  b.writeUInt32LE(i % 7, 4);
  b.writeUInt32LE(i % 5 === 0 ? 0x200 : 0, 8);
  return b;
}

// Reads the manifest in a loop for the given time and says what it saw: a
// read that cannot open the file, an empty one, one that is not JSON, and one
// that is JSON but neither of the two manifests being written.
const READER = `
const fs = require('fs');
const [file, ms, a, b] = process.argv.slice(2);
const whole = new Set([fs.readFileSync(a, 'utf8'), fs.readFileSync(b, 'utf8')]);
const end = Date.now() + Number(ms);
const seen = { reads: 0, refused: 0, empty: 0, notJson: 0, neither: 0, firstBad: '' };
while (Date.now() < end) {
  seen.reads++;
  let t;
  try { t = fs.readFileSync(file, 'utf8'); } catch (e) { seen.refused++; seen.firstBad = seen.firstBad || e.code || String(e); continue; }
  if (t.length === 0) { seen.empty++; continue; }
  if (whole.has(t)) continue;
  try { JSON.parse(t); seen.neither++; } catch (e) { seen.notJson++; }
  seen.firstBad = seen.firstBad || ('a ' + t.length + ' byte read');
}
process.stdout.write(JSON.stringify(seen));
`;

function race(dataDir, write, orders, ms) {
  const manifestGen = load(path.join(__dirname, '..', 'ts', 'manifestGen.ts'));
  const file = path.join(dataDir, 'manifest.json');
  // The two whole manifests, as the reader compares them.
  const texts = orders.map((order, i) => {
    manifestGen.generateManifest({ dataDir, loadOrder: order }, (p, text) => fs.writeFileSync(p, text));
    const keep = path.join(work, 'whole-' + i + '.json');
    fs.copyFileSync(file, keep);
    return keep;
  });
  const reader = path.join(work, 'reader.js');
  fs.writeFileSync(reader, READER);
  const child = cp.spawn(process.execPath, [reader, file, String(ms)].concat(texts),
    { stdio: ['ignore', 'pipe', 'inherit'] });
  let out = '';
  child.stdout.on('data', (d) => { out += d; });
  return new Promise((resolve) => {
    let writes = 0, writeErrors = 0, firstWriteError = '';
    // Starts writing once the reader is running, and stops when it stops.
    let running = true;
    child.on('spawn', function loop() {
      if (!running) return;
      for (let k = 0; k < 10; k++) {
        try {
          manifestGen.generateManifest({ dataDir, loadOrder: orders[writes % 2] }, write);
        } catch (e) {
          writeErrors++;
          firstWriteError = firstWriteError || String(e.message || e);
        }
        writes++;
      }
      setImmediate(loop);
    });
    child.on('close', () => {
      running = false;
      let seen = null;
      try { seen = JSON.parse(out); } catch (e) { seen = { reads: 0, parseError: out }; }
      resolve({ writes, writeErrors, firstWriteError, seen });
    });
  });
}

(async () => {
  try {
    check('the addon exports writeFileWhole, usable before a ScampServer exists',
          typeof addon.writeFileWhole === 'function', typeof addon.writeFileWhole);

    const dataDir = path.join(work, 'data');
    fs.mkdirSync(dataDir);
    // About the size of a real manifest (Dev's is some 40 KB): 260 plugins.
    const names = [];
    for (let i = 0; i < 260; i++) {
      const name = 'Some Plugin Name ' + i + (i % 5 === 0 ? '.esl' : '.esp');
      fs.writeFileSync(path.join(dataDir, name), plugin(i));
      names.push(name);
    }
    const orders = [names, names.slice(0, 200)];

    const whole = await race(dataDir, (p, text) => addon.writeFileWhole(p, text), orders, 3000);
    const s = whole.seen;
    console.log('      whole: ' + whole.writes + ' writes, ' + JSON.stringify(s));
    check('every whole write of the manifest went in', whole.writeErrors === 0,
          whole.writeErrors + ' refused, first: ' + whole.firstWriteError);
    check('the reader got to read while it was written (' + (s.reads || 0) + ' reads)', (s.reads || 0) >= 100,
          JSON.stringify(s));
    check('every read was the old manifest or the new one, whole: none empty, cut short or refused',
          s.reads > 0 && s.refused === 0 && s.empty === 0 && s.notJson === 0 && s.neither === 0, JSON.stringify(s));
    const left = fs.readdirSync(dataDir).filter((f) => f.startsWith('.'));
    check('no new file is left beside the manifest', left.length === 0, left.join(', '));
    check('the manifest is a whole one afterwards',
          (() => { try { return Array.isArray(JSON.parse(fs.readFileSync(path.join(dataDir, 'manifest.json'), 'utf8')).mods); } catch (e) { return false; } })());

    // The write it replaces, measured the same way and printed for the record.
    const inPlace = await race(dataDir, (p, text) => fs.writeFileSync(p, text), orders, 3000);
    const t = inPlace.seen;
    const bad = (t.refused || 0) + (t.empty || 0) + (t.notJson || 0) + (t.neither || 0);
    console.log('      measured, not a check: written in place, ' + bad + ' of ' + (t.reads || 0) +
                ' reads were not a whole manifest (' + JSON.stringify(t) + ')');
  } finally {
    fs.rmSync(work, { recursive: true, force: true });
  }
  console.log(failed ? failed + ' failed' : 'manifestWhole: all passed');
  process.exitCode = failed ? 1 : 0;
})();
