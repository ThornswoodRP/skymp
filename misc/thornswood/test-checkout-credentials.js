'use strict';
// misc/thornswood/test-checkout-credentials.js
//
// Every actions/checkout in a thornswood-* workflow sets
// persist-credentials: false, and every thornswood-* workflow names its token
// at the top (a permissions block), so no job holds a token it did not ask
// for.
//
// WHY. Thornswood #6093. actions/checkout leaves the job's token in
// .git/config unless told not to, where every later step, and anything a
// build or a test runs, can read it. The three checkouts of
// thornswood-pr-windows.yml left it there, and that file had no top-level
// permissions block, while every other thornswood-* workflow here and every
// checkout in the Thornswood repository (Thornswood #5880) did not. Nothing
// checked it, so the next checkout added could leave it again.
//
// It first proves itself on made-up workflows, so a check that reads nothing
// fails here too.
//
// Read only.
const fs = require('fs');
const path = require('path');

const ROOT = path.join(__dirname, '..', '..');
const WORKFLOWS = path.join(ROOT, '.github', 'workflows');
let pass = 0, fail = 0;
function yes(what, cond) {
  if (cond) { pass++; console.log('PASS  ' + what); } else { fail++; console.log('FAIL  ' + what); }
}

// Each actions/checkout step: its line, and whether its with: block sets
// persist-credentials: false.
function checkouts(text) {
  const lines = text.replace(/\r/g, '').split('\n');
  const found = [];
  lines.forEach((line, i) => {
    const m = /^(\s*)(?:- )?uses:\s*actions\/checkout@/.exec(line);
    if (!m) return;
    // The step's own keys sit at the indent of "uses:".
    const keyIndent = line.indexOf('uses:');
    let off = false;
    for (let j = i + 1; j < lines.length; j++) {
      const l = lines[j];
      if (!l.trim() || /^\s*#/.test(l)) continue;
      const ind = l.search(/\S/);
      if (ind < keyIndent || (ind === keyIndent - 2 && /^\s*- /.test(l))) break;
      if (/^\s*persist-credentials:\s*false\s*(#.*)?$/.test(l) && ind > keyIndent) off = true;
    }
    found.push({ line: i + 1, off: off });
  });
  return found;
}
const topPermissions = text => /^permissions:/m.test(text.replace(/\r/g, ''));

// ---- the check proves itself ----------------------------------------------
const good = [
  'permissions: {}',
  'jobs:',
  '  a:',
  '    steps:',
  '      - uses: actions/checkout@0000000000000000000000000000000000000000 # v1',
  '        with:',
  '          submodules: false',
  '          persist-credentials: false',
  '      - name: next',
  '        uses: actions/checkout@0000000000000000000000000000000000000000 # v1',
  '        with:',
  '          persist-credentials: false',
  ''].join('\n');
const bad = [
  'jobs:',
  '  a:',
  '    steps:',
  '      - uses: actions/checkout@0000000000000000000000000000000000000000 # v1',
  '        with:',
  '          submodules: false',
  '      - uses: actions/setup-node@0000000000000000000000000000000000000000 # v1',
  '        with:',
  '          persist-credentials: false',
  ''].join('\n');
const g = checkouts(good), b = checkouts(bad);
yes('it reads two checkouts that set it in a made-up workflow, and finds both set',
  g.length === 2 && g.every(c => c.off) && topPermissions(good));
yes('and a checkout that leaves it, even with the next step setting it, as left',
  b.length === 1 && !b[0].off && !topPermissions(bad));

// ---- the real workflows ---------------------------------------------------
const files = fs.readdirSync(WORKFLOWS).filter(f => /^thornswood-.*\.ya?ml$/.test(f)).sort();
yes('it reads the thornswood-* workflows (' + files.length + ')', files.length > 0);
let total = 0;
for (const f of files) {
  const text = fs.readFileSync(path.join(WORKFLOWS, f), 'utf8');
  const cs = checkouts(text);
  total += cs.length;
  const left = cs.filter(c => !c.off).map(c => c.line);
  yes(f + ': every checkout sets persist-credentials: false (' + cs.length + ')' +
    (left.length ? ', not the one(s) at line ' + left.join(', ') : ''), left.length === 0);
  yes(f + ': names its token at the top (permissions:)', topPermissions(text));
}
yes('and there are checkouts to read (' + total + ')', total > 0);

console.log('');
console.log(pass + ' passed, ' + fail + ' failed');
process.exitCode = fail ? 1 : 0;
