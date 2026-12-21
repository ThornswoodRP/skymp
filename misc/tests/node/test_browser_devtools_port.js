'use strict';
// Thornswood #9067: a release client opens no DevTools server. Both of
// SkyrimPlatform's browsers set CEF's remote debugging port only in a debug
// build. Tilted has since #919 (MyChromiumApp.cpp); NirnLab, the browser
// every client with the collection runs, set 9000 in every build, so the
// game's page could be driven by any program on the machine through
// 127.0.0.1:9000. These checks read the sources, since the browsers need the
// game.
const fs = require('node:fs'), path = require('node:path');
const root = path.join(__dirname, '../../..');
const read = (f) => fs.readFileSync(path.join(root, f), 'utf8');
let failed = 0;
function check(name, ok)
{
  console.log((ok ? 'PASS ' : 'FAIL ') + name);
  if (!ok)
    failed++;
}
const code = (s) =>
  s.replace(/\/\/[^\n]*/g, '').replace(/\/\*[\s\S]*?\*\//g, '');

// The port each preprocessor branch gives, from #ifdef DEBUG to #endif.
function branches(src, setting)
{
  const at = src.indexOf('#ifdef DEBUG');
  const end = at < 0 ? -1 : src.indexOf('#endif', at);
  if (at < 0 || end < 0)
    return null;
  const block = src.slice(at, end);
  const split = block.indexOf('#else');
  const debug = split < 0 ? block : block.slice(0, split);
  const release = split < 0 ? '' : block.slice(split);
  const port = (s) => {
    const m =
      new RegExp(setting.replace('.', '\\.') + '\\s*=\\s*(\\d+)').exec(s);
    return m ? Number(m[1]) : null;
  };
  return {
    debug : port(debug),
    release : port(release),
    outside : port(src.slice(0, at) + src.slice(end))
  };
}

const nirnlab = code(read(
  'skyrim-platform/src/platform_se/skyrim_platform/BrowserApiNirnLab.cpp'));
const n = branches(nirnlab, 'settings.remoteDebuggingPort');
check('NirnLab sets its DevTools port under #ifdef DEBUG', !!n);
check('NirnLab: a debug build keeps DevTools on 9000', n && n.debug === 9000);
check('NirnLab: a release build sets port 0, which CEF opens no server for',
      n && n.release === 0);
check('NirnLab: no port is set outside those branches',
      n && n.outside === null);

const tilted = code(read('skyrim-platform/src/tilted/ui/MyChromiumApp.cpp'));
const t = branches(tilted, 'settings.remote_debugging_port');
check('Tilted sets its DevTools port only under #ifdef DEBUG',
      !!t && t.debug === 9000 && t.release === null && t.outside === null);

console.log(failed ? `${failed} failed` : 'all passed');
process.exit(failed ? 1 : 0);
