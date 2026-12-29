'use strict';
// Thornswood #4618. Builds test_tome_read_native.cpp against the real
// TomeRead.h and runs it, then reads the hook and the plugin call for what
// needs the game to run: nothing is replaced before both checks passed, it is
// installed, a reload gives the reads back, and both typings name the call
// and the event.
const fs = require('node:fs'), path = require('node:path'), os = require('node:os'), cp = require('node:child_process');
const root = path.join(__dirname, '../../..');
const headers = path.join(root, 'skyrim-platform/src/platform_lib');
const platform = path.join(root, 'skyrim-platform/src/platform_se/skyrim_platform');
const read = file => fs.existsSync(file) ? fs.readFileSync(file, 'utf8').replace(/\r\n/g, '\n') : '';

let failed = 0;
function check(what, ok) {
  console.log((ok ? 'ok   ' : 'FAIL ') + what);
  if (!ok) failed++;
}

const work = fs.mkdtempSync(path.join(os.tmpdir(), 'thornswood-native-tomeread-'));
try {
  const fixture = path.join(__dirname, 'test_tome_read_native.cpp');
  const exe = path.join(work, process.platform === 'win32' ? 'tome.exe' : 'tome');
  const {command: compiler, env} = require('./cxx').compiler();
  const args = process.platform === 'win32'
    ? ['/nologo', '/EHsc', '/std:c++17', '/I' + headers, '/Fe:' + exe, '/Fo:' + path.join(work, 'tome.obj'), fixture]
    : ['-std=c++17', '-Wall', '-Wextra', '-I' + headers, fixture, '-o', exe];
  const build = cp.spawnSync(compiler, args, {encoding: 'utf8', cwd: work, env});
  process.stdout.write(build.stdout || ''); process.stderr.write(build.stderr || '');
  if (build.error) throw build.error;
  check('the fixture builds', build.status === 0);
  if (build.status === 0) {
    const run = cp.spawnSync(exe, [], {encoding: 'utf8'});
    process.stdout.write(run.stdout || ''); process.stderr.write(run.stderr || '');
    check('a tome read is a request, and every other book reads as before',
      run.status === 0 && /TomeRead ok/.test(run.stdout || ''));
  }
} finally {
  fs.rmSync(work, {recursive: true, force: true});
}

const api = read(path.join(platform, 'TomeReadApi.cpp'));
const install = api.slice(api.indexOf('bool TomeReadApi::Install()'), api.indexOf('void TomeReadApi::Clear()'));
const at = [install.indexOf('!TomeRead::IsRead('), install.indexOf('if (!found)'), install.indexOf('write_call<5>(site, &ReadBook)')];
check('nothing is replaced unless the read and its callers are as expected',
  at[0] > 0 && at[0] < at[1] && at[1] < at[2] &&
  install.slice(at[0], at[1]).includes('return false;') && install.slice(at[1], at[2]).includes('return false;'));
check('the script is told when the reads could not be hooked',
  /if \(!g_tomeReadInstalled\.load\(\)\) \{\s*return Napi::Boolean::New\(info\.Env\(\), false\);/.test(api));
check('the scripts hear which tome was read', /SendEvent\("tomeRead", \{ obj \}\)/.test(api) && /obj\.Set\("bookId"/.test(api));
check('the hook is installed at the plugin\'s load', /TomeReadApi::Install\(\);/.test(read(path.join(platform, 'main.cpp'))));
const sp = read(path.join(platform, 'SkyrimPlatform.cpp'));
check('plugins have the call', /TomeReadApi::Register\(env, e\);/.test(sp) && /exports\.Set\("setTomeReadsAsked"/.test(api));
check('a reload of the plugins gives the reads back', /TomeReadApi::Clear\(\);/.test(sp) && /g_tomeReadsAsked\.store\(false\);/.test(api));
check('the event can be subscribed to', /EmplaceEvent\("tomeRead"\)/.test(read(path.join(platform, 'EventManager.cpp'))));
for (const file of ['Definitions.txt', 'skyrimPlatform.ts']) {
  const types = read(path.join(root, 'skyrim-platform/src/platform_se/codegen/convert-files', file));
  check(file + ' declares the call and the event',
    /export declare function setTomeReadsAsked\(asked: boolean\): boolean/.test(types) &&
    /on\(eventName: 'tomeRead', callback: \(event: TomeReadEvent\) => void\): EventHandle/.test(types));
}

if (failed) { console.log(failed + ' failed'); process.exit(1); }
console.log('all passed');
