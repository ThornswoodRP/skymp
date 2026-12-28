'use strict';
// Thornswood #9061. The function dump the game writes (9 + O + L) can be made
// into typings. Builds test_functions_dump_native.cpp against the real
// FunctionsDumpScripts.h, gives the dump it prints to the real typings
// builder, and reads what the builder wrote. Then reads the dump code for what
// needs the game to run. Before this the dump had an empty parent for every
// class, and the builder stopped on it.
const fs = require('node:fs'), path = require('node:path'), os = require('node:os'), cp = require('node:child_process');
const root = path.join(__dirname, '../../..');
const platform = path.join(root, 'skyrim-platform/src/platform_se/skyrim_platform');
const types = 'skyrim-platform/src/platform_se/codegen/convert-files';
const builder = 'skyrim-platform/tools/ts_converter/index.js';
const read = name => fs.readFileSync(path.join(platform, name), 'utf8').replace(/\r\n/g, '\n');

let failed = 0;
function check(what, ok) {
  console.log((ok ? 'ok   ' : 'FAIL ') + what);
  if (!ok) failed++;
}

const work = fs.mkdtempSync(path.join(os.tmpdir(), 'thornswood-native-functionsdump-'));
try {
  const fixture = path.join(__dirname, 'test_functions_dump_native.cpp');
  const exe = path.join(work, process.platform === 'win32' ? 'dump.exe' : 'dump');
  const { command: compiler, env } = require('./cxx').compiler();
  const args = process.platform === 'win32'
    ? ['/nologo', '/EHsc', '/std:c++17', '/I' + platform, '/Fe:' + exe, '/Fo:' + path.join(work, 'dump.obj'), fixture]
    : ['-std=c++17', '-Wall', '-Wextra', '-I' + platform, fixture, '-o', exe];
  const build = cp.spawnSync(compiler, args, { encoding: 'utf8', cwd: work, env });
  process.stdout.write(build.stdout || ''); process.stderr.write(build.stderr || '');
  if (build.error) throw build.error;
  check('the fixture builds', build.status === 0);
  if (build.status === 0) {
    const run = cp.spawnSync(exe, [], { encoding: 'utf8' });
    process.stderr.write(run.stderr || '');
    check('the scripts complete the dump', run.status === 0);

    // The builder finds its files from its own folder, so it gets a tree.
    fs.mkdirSync(path.join(work, types), { recursive: true });
    fs.mkdirSync(path.dirname(path.join(work, builder)), { recursive: true });
    fs.copyFileSync(path.join(root, builder), path.join(work, builder));
    fs.writeFileSync(path.join(work, types, 'Definitions.txt'), '');
    fs.writeFileSync(path.join(work, types, 'FunctionsDump.txt'), run.stdout);
    const made = cp.spawnSync(process.execPath, [path.join(work, builder)], { encoding: 'utf8' });
    process.stderr.write(made.stderr || '');
    check('the typings builder takes the dump', made.status === 0);
    const out = path.join(work, types, 'skyrimPlatform.ts');
    const ts = fs.existsSync(out) ? fs.readFileSync(out, 'utf8') : '';
    check('a class extends what its script extends',
      /class Actor extends ObjectReference \{/.test(ts) && /class ObjectReference extends Form \{/.test(ts) &&
      /class Form extends PapyrusObject \{/.test(ts));
    check('arguments have the names their script gives them',
      /  fire\(akWeapon: Weapon \| null, akShot: Projectile \| null\): void\n/.test(ts) &&
      /  static create\(eventName: string\): number\n/.test(ts));
    const classes = new Set([...ts.matchAll(/^export declare class (\w+)/gm)].map(m => m[1]));
    const named = [...ts.matchAll(/(?:extends |: )([A-Z]\w+)/g)].map(m => m[1]).filter(n => n !== 'PapyrusObject');
    check('every class the typings name is in them', named.length > 5 && named.every(n => classes.has(n)));
  }
} finally {
  fs.rmSync(work, { recursive: true, force: true });
}

const dump = read('DumpFunctions.cpp');
check('the dump is completed from the scripts before it is written',
  dump.indexOf('FunctionsDumpScripts::Complete(root, LoadScript)') > 0 &&
  dump.indexOf('FunctionsDumpScripts::Complete(root, LoadScript)') < dump.indexOf('root.Serialize(archive)'));
check('a script is opened the way the game opens it, archives included',
  /RE::BSResourceNiBinaryStream stream\("Scripts\\\\" \+ className \+ "\.pex"\)/.test(dump) && !/directory_iterator/.test(dump));
check('the log says what was written, or that nothing was',
  /spdlog::info\("DumpFunctions::Run: wrote/.test(dump) && /spdlog::error\("DumpFunctions::Run: nothing was written/.test(dump));
check('the dump names a module by its file, not its folder',
  /result\.moduleName =\s*FunctionsDumpScripts::ModuleFileName\(/.test(read('FunctionsDumpFactory.cpp')));
check('9 + O + L still runs it', /pressed\('9'\) && pressed\('O'\) && pressed\('L'\)/.test(read('main.cpp')));

if (failed) { console.log(failed + ' failed'); process.exit(1); }
console.log('all passed');
