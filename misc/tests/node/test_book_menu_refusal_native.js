'use strict';
// Thornswood #8872. Builds test_book_menu_refusal_native.cpp against the real
// BookMenuRefusal.h and runs it, then reads the hook and the plugin call for
// what needs the game to run: the hook stands on the calls it found and only
// on those, it is installed, and both typings name the call and the event.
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

const work = fs.mkdtempSync(path.join(os.tmpdir(), 'thornswood-native-bookrefusal-'));
try {
  const fixture = path.join(__dirname, 'test_book_menu_refusal_native.cpp');
  const exe = path.join(work, process.platform === 'win32' ? 'refusal.exe' : 'refusal');
  const {command: compiler, env} = require('./cxx').compiler();
  const args = process.platform === 'win32'
    ? ['/nologo', '/EHsc', '/std:c++17', '/I' + headers, '/Fe:' + exe, '/Fo:' + path.join(work, 'refusal.obj'), fixture]
    : ['-std=c++17', '-Wall', '-Wextra', '-I' + headers, fixture, '-o', exe];
  const build = cp.spawnSync(compiler, args, {encoding: 'utf8', cwd: work, env});
  process.stdout.write(build.stdout || ''); process.stderr.write(build.stderr || '');
  if (build.error) throw build.error;
  check('the fixture builds', build.status === 0);
  if (build.status === 0) {
    const run = cp.spawnSync(exe, [], {encoding: 'utf8'});
    process.stdout.write(run.stdout || ''); process.stderr.write(run.stderr || '');
    check('a named record stays shut, is told by its copy, and every other book opens',
      run.status === 0 && /BookMenuRefusal ok/.test(run.stdout || ''));
  }
} finally {
  fs.rmSync(work, {recursive: true, force: true});
}

const api = read(path.join(platform, 'BookMenuRefusalApi.cpp'));
const install = api.slice(api.indexOf('bool BookMenuRefusalApi::Install()'), api.indexOf('void BookMenuRefusalApi::Clear()'));
check('nothing is replaced unless the game\'s calls are the expected three',
  install.indexOf('FindSites(') > 0 && install.indexOf('return false;', install.indexOf('FindSites(')) > 0 &&
  install.indexOf('return false;', install.indexOf('FindSites(')) < install.indexOf('write_call<5>(site, &OpenBookMenu)'));
check('the script is told when it cannot refuse', /if \(!g_bookMenuInstalled\.load\(\) \|\|\s*!RE::TESForm::LookupByID<RE::TESObjectBOOK>\(bookId\)\) \{\s*return Napi::Boolean::New\(info\.Env\(\), false\);/.test(api));
check('the scripts hear the refused read with the copy\'s name',
  /obj\.Set\("name", Napi::String::New\(env, read\.name\)\);/.test(api) && /SendEvent\("bookMenuRefused", \{ obj \}\)/.test(api));
check('the hook is installed at the plugin\'s load', /BookMenuRefusalApi::Install\(\);/.test(read(path.join(platform, 'main.cpp'))));
const sp = read(path.join(platform, 'SkyrimPlatform.cpp'));
check('plugins have the call', /BookMenuRefusalApi::Register\(env, e\);/.test(sp) && /exports\.Set\("setBookMenuRefused"/.test(api));
check('a reload of the plugins gives every book back', /BookMenuRefusalApi::Clear\(\);/.test(sp));
check('the event can be subscribed to', /EmplaceEvent\("bookMenuRefused"\)/.test(read(path.join(platform, 'EventManager.cpp'))));
for (const file of ['Definitions.txt', 'skyrimPlatform.ts']) {
  const types = read(path.join(root, 'skyrim-platform/src/platform_se/codegen/convert-files', file));
  check(file + ' declares the call and the event',
    /export declare function setBookMenuRefused\(bookFormId: number, refused: boolean\): boolean/.test(types) &&
    /on\(eventName: 'bookMenuRefused', callback: \(event: BookMenuRefusedEvent\) => void\): EventHandle/.test(types));
}

if (failed) { console.log(failed + ' failed'); process.exit(1); }
console.log('all passed');
