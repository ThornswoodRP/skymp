'use strict';
// Thornswood #9816. Builds test_compass_dots_native.cpp against the real
// CompassDots.h and runs it, then reads the hook and the plugin call for what
// needs the game to run: the game's own Update goes first, the dots live in
// the movie's MarkerHolder, and both typings name the call.
const fs = require('node:fs'), path = require('node:path'), os = require('node:os'), cp = require('node:child_process');
const root = path.join(__dirname, '../../..');
const headers = path.join(root, 'skyrim-platform/src/platform_lib');
const platform = path.join(root, 'skyrim-platform/src/platform_se/skyrim_platform');
const read = file => fs.readFileSync(file, 'utf8').replace(/\r\n/g, '\n');

let failed = 0;
function check(what, ok) {
  console.log((ok ? 'ok   ' : 'FAIL ') + what);
  if (!ok) failed++;
}

const work = fs.mkdtempSync(path.join(os.tmpdir(), 'thornswood-native-compassdots-'));
try {
  const fixture = path.join(__dirname, 'test_compass_dots_native.cpp');
  const exe = path.join(work, process.platform === 'win32' ? 'compassdots.exe' : 'compassdots');
  const {command: compiler, env} = require('./cxx').compiler();
  const args = process.platform === 'win32'
    ? ['/nologo', '/EHsc', '/std:c++17', '/I' + headers, '/Fe:' + exe, '/Fo:' + path.join(work, 'compassdots.obj'), fixture]
    : ['-std=c++17', '-Wall', '-Wextra', '-I' + headers, fixture, '-o', exe];
  const build = cp.spawnSync(compiler, args, {encoding: 'utf8', cwd: work, env});
  process.stdout.write(build.stdout || ''); process.stderr.write(build.stderr || '');
  if (build.error) throw build.error;
  check('the fixture builds', build.status === 0);
  if (build.status === 0) {
    const run = cp.spawnSync(exe, [], {encoding: 'utf8'});
    process.stdout.write(run.stdout || ''); process.stderr.write(run.stderr || '');
    check('a dot stands where the movie would put a marker of its own', run.status === 0 && /CompassDots ok/.test(run.stdout || ''));
  }
} finally {
  fs.rmSync(work, {recursive: true, force: true});
}

const hook = read(path.join(platform, 'CompassDotsHook.cpp'));
const update = hook.slice(hook.indexOf('void Update(RE::HUDObject* self)'), hook.indexOf('void CompassDotsHook::Install()'));
check('the hook is on Compass::Update', /VTABLE_Compass\[0\] \};\s*_Update = reinterpret_cast<UpdateFn\*>\(vtbl\.write_vfunc\(0x1, Update\)\)/.test(hook));
check('the game does its own first', update.indexOf('_Update(self);') > 0 && update.indexOf('_Update(self);') < update.indexOf('DrawDots(self);'));
check('the dots are in the strip\'s own marker holder', /GetMember\("MarkerHolder", &holder\)/.test(hook) && /holder\.CreateEmptyMovieClip/.test(hook));
check('no dots and none drawn costs nothing', /if \(dots\.empty\(\) && g_drawn == 0\) \{\s*return;/.test(hook));
check('the hook is installed', /CompassDotsHook::Install\(\);/.test(read(path.join(platform, 'Hooks.cpp'))));
check('plugins have the call', /CompassDotsApi::Register\(env, e\);/.test(read(path.join(platform, 'SkyrimPlatform.cpp'))) &&
  /exports\.Set\(\s*"setCompassDots"/.test(read(path.join(platform, 'CompassDotsApi.h'))));
for (const file of ['Definitions.txt', 'skyrimPlatform.ts']) {
  check(file + ' declares setCompassDots', /export declare function setCompassDots\(dots: \{ x: number, y: number, color: number \}\[\]\): void/.test(
    read(path.join(root, 'skyrim-platform/src/platform_se/codegen/convert-files', file))));
}

if (failed) { console.log(failed + ' failed'); process.exit(1); }
console.log('all passed');
