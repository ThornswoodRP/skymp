'use strict';
// Thornswood: a component of skymp5-front styles only itself. Its stylesheet is
// on the one page every panel is drawn on, so a rule for a bare element there,
// such as input::placeholder, also changes that element in every other panel.
//
// 23 Dec 2026, dev 1.3.278: the search box of the Esc menu had SkyrimInput's
// placeholder, Big Shoulders at 20px, beside text in the menu's own font.
const fs = require('node:fs'), path = require('node:path');
const src = path.join(__dirname, '../skymp5-front/src');
// The page itself: html, body and the reset over everything.
const PAGE = ['main.scss'];
let failed = 0;
function check(name, ok) {
  console.log((ok ? 'PASS ' : 'FAIL ') + name);
  if (!ok) failed++;
}
function sheets(dir) {
  return fs.readdirSync(dir, { withFileTypes: true }).flatMap((e) =>
    e.isDirectory() ? sheets(path.join(dir, e.name)) : /\.(scss|css)$/.test(e.name) ? [path.join(dir, e.name)] : []);
}
// The selectors no rule stands around: only @media and @supports, which scope nothing.
function outermost(text) {
  const out = [], stack = [];
  let from = 0;
  text = text.replace(/\/\*[\s\S]*?\*\//g, '').replace(/^\s*\/\/.*$/gm, '').replace(/\s\/\/.*$/gm, '');
  for (let i = 0; i < text.length; i++) {
    if (text[i] === ';') from = i + 1;
    if (text[i] === '}') { stack.pop(); from = i + 1; }
    if (text[i] !== '{') continue;
    const head = text.slice(from, i).trim();
    if (head[0] !== '@' && stack.every((s) => /^@(media|supports)/.test(s))) out.push(...head.split(',').map((s) => s.trim()));
    stack.push(head);
    from = i + 1;
  }
  return out;
}
const files = sheets(src).filter((f) => !PAGE.includes(path.relative(src, f)));
const bare = files.flatMap((f) => outermost(fs.readFileSync(f, 'utf8')).filter((s) => /^(\*|:|[a-z])/i.test(s) && !/[.#]/.test(s)).map((s) => path.relative(src, f) + ': ' + s));
check('the stylesheets are found (' + files.length + ')', files.length > 5);
check('none styles a bare element' + (bare.length ? ': ' + bare.join(' | ') : ''), !bare.length);
check('a bare element inside @media is seen', outermost('@media screen {\n  input::placeholder { color: red; }\n}').join() === 'input::placeholder');
check('one inside a component is not', outermost('.a {\n  input { color: red; }\n}').join() === '.a');
process.exit(failed ? 1 : 0);
