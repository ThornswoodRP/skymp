// test-load-order-check.js
//
//     node skymp5-client/test-load-order-check.js
//
// Thornswood #1268. getServerMods returns null when the server never answered;
// verifyLoadOrder then shows a plain "did not answer" notice, not LOAD ORDER
// WARNING/ERROR. A real mismatch still says LOAD ORDER ERROR.
//
// Thornswood #1715. The game numbers full plugins (Game.getModName) and light
// plugins (Game.getLightModName) apart, and the server's manifest lists them
// apart too ("mods" and "light"). Each list is compared with the server's on
// its own; a server whose manifest has no light list has none to compare.
//
// It runs the decision helpers in loadOrderCheck.ts themselves, transpiled with
// the client's own TypeScript (yarn install in skymp5-client first), then
// checks the TypeScript sources still name the same messages and lists.
'use strict';

const fs = require('fs');
const path = require('path');
const Module = require('module');

const ROOT = __dirname;
let pass = 0;
let fail = 0;

function yes(what, cond) {
  if (cond) {
    pass++;
    console.log('PASS  ' + what);
  } else {
    fail++;
    console.log('FAIL  ' + what);
  }
}

function load(file) {
  const ts = require(path.join(ROOT, 'node_modules', 'typescript'));
  const source = fs.readFileSync(file, 'utf8');
  const out = ts.transpileModule(source, {
    compilerOptions: { module: ts.ModuleKind.CommonJS, target: ts.ScriptTarget.ES2019 },
  }).outputText;
  const m = new Module(file);
  m.filename = file;
  m.paths = Module._nodeModulePaths(path.dirname(file));
  m._compile(out, file);
  return m.exports;
}

const { evaluateLoadOrder, screenNoticeForEval, isStorefrontPlugin } = load(
  path.join(ROOT, 'src/services/services/loadOrderCheck.ts'),
);

const mod = (filename, size, crc32) => ({ filename, size, crc32 });
const lists = (mods, light) => ({ mods, light: light || [] });

// --- unreachable vs mismatch ---
const client = lists([mod('Skyrim.esm', 1, 1), mod('Update.esm', 2, 2)]);

const unreachable = evaluateLoadOrder(client, null);
yes('null server mods is unreachable', unreachable.kind === 'unreachable');
const unreachableNotice = screenNoticeForEval(unreachable, false);
yes(
  'unreachable notice has no LOAD ORDER wording',
  !!unreachableNotice &&
    unreachableNotice.text.indexOf('LOAD ORDER') === -1 &&
    unreachableNotice.text.indexOf('did not answer') !== -1 &&
    unreachableNotice.text.indexOf('could not be checked') !== -1,
);

const emptyList = evaluateLoadOrder(client, { mods: [] });
yes(
  'empty server list is tooManyClientMods, not unreachable',
  emptyList.kind === 'tooManyClientMods',
);
const emptyNotice = screenNoticeForEval(emptyList, false);
yes(
  'empty-list notice still says LOAD ORDER WARNING',
  !!emptyNotice && emptyNotice.text.indexOf('LOAD ORDER WARNING') === 0,
);

const storefront = ['Skyrim.esm','Update.esm','Dawnguard.esm','HearthFires.esm','Dragonborn.esm',
  'ccBGSSSE001-Fish.esm','ccBGSSSE025-AdvDSGS.esm','ccBGSSSE037-Curios.esl','ccQDRSSE001-SurvivalMode.esl','_ResourcePack.esl'];
const official = storefront.map((name, i) => mod(name, 100+i, 123+i));
const clientOfficial = official.map(row => mod(row.filename.toUpperCase(), 0, 0));
yes('all ten official storefront files compare by names only',
  evaluateLoadOrder(lists(clientOfficial), {mods:official}).kind === 'ok');
yes('names and order of storefront masters are still required',
  evaluateLoadOrder(lists([clientOfficial[1],clientOfficial[0],...clientOfficial.slice(2)]), {mods:official}).kind === 'mismatch');
yes('official light plugins are also compared by name only',
  evaluateLoadOrder(lists([clientOfficial[0]],clientOfficial.slice(7)), {mods:[official[0]],light:official.slice(7)}).kind === 'ok');
const mismatch = evaluateLoadOrder(
  lists([mod('Skyrim.esm', 1, 1), mod('ThirdParty.esm', 2, 9)]),
  { mods: [mod('Skyrim.esm', 1, 1), mod('ThirdParty.esm', 2, 2)] },
);
yes('crc mismatch is mismatch', mismatch.kind === 'mismatch' && mismatch.indices[0] === 1);
const mismatchNotice = screenNoticeForEval(mismatch, false);
yes(
  'mismatch notice says LOAD ORDER ERROR',
  !!mismatchNotice && mismatchNotice.text.indexOf('LOAD ORDER ERROR') === 0,
);

const unknown = evaluateLoadOrder(lists([mod('ThirdParty.esp',0,0)]), {mods:[mod('ThirdParty.esp',123,5)]});
yes('unreadable third-party file is unmeasured, never a verified match',unknown.kind==='unmeasured');
yes('unmeasured is yellow, not red',screenNoticeForEval(unknown,false).color[1]===255);
yes('CRC32 zero is a valid measured value',evaluateLoadOrder(lists([mod('A.esp',10,0)]),{mods:[mod('A.esp',10,0)]}).kind==='ok');
// Thornswood #10163. Both sides write a crc32 as a signed 32 bit number, so one
// below zero is a measured value like any other. The bytes are the check value
// every crc32 is known by, whose own is 0xcbf43926: the server's library must
// give it signed, and the platform must hand the client the same.
const serverCrc = require(path.join(ROOT, '..', 'skymp5-server', 'node_modules', 'crc-32')).buf(Buffer.from('123456789'));
yes('the server writes the crc32 as a signed number', serverCrc === (0xcbf43926 | 0) && serverCrc < 0);
yes('the platform gives the client the same signed number',
  /int src32signed = static_cast<int>\(cppResult\.crc32\);[\s\S]*Set\("crc32", Napi::Number::New\(info\.Env\(\), src32signed\)\)/.test(
    fs.readFileSync(path.join(ROOT, '..', 'skyrim-platform/src/platform_se/skyrim_platform/FileInfoApi.cpp'), 'utf8')));
yes('matching plugins with a crc32 below zero are ok, full and light',
  evaluateLoadOrder(lists([mod('A.esp',9,serverCrc)],[mod('B.esl',9,serverCrc)]),
    {mods:[mod('A.esp',9,serverCrc)],light:[mod('B.esl',9,serverCrc)]}).kind==='ok');
yes('other bytes are a mismatch when the crc32 is below zero',
  evaluateLoadOrder(lists([mod('A.esp',9,serverCrc)]),{mods:[mod('A.esp',9,serverCrc + 1)]}).kind==='mismatch');
yes('the lowest and highest crc32 are measured values',
  [-0x80000000, 0x7fffffff].every(crc =>
    evaluateLoadOrder(lists([mod('A.esp',9,crc)]),{mods:[mod('A.esp',9,crc)]}).kind==='ok'));
yes('a crc32 that is no number at all is unmeasured',
  evaluateLoadOrder(lists([mod('A.esp',9,1)]),{mods:[mod('A.esp',9,undefined)]}).kind==='unmeasured');
yes('unmeasured full plugin cannot conceal definite light order mismatch',
  evaluateLoadOrder(lists([mod('A.esp',0,0)],[mod('B.esl',1,1)]),{mods:[mod('A.esp',10,10)],light:[mod('C.esl',1,1)]}).kind==='mismatch');
yes('invalid plugin array returns unavailable',evaluateLoadOrder(lists([mod('A.esp',10,0)]),{mods:[{}]}).kind==='unavailable');
yes('a third-party suffix similar to official masters receives no exception',
  evaluateLoadOrder(lists([mod('ccBGSSSE001-Fish-copy.esm',10,9)]),{mods:[mod('ccBGSSSE001-Fish-copy.esm',10,8)]}).kind==='mismatch');
const ok = evaluateLoadOrder(lists([mod('A.esp', 10, 20)]), { mods: [mod('a.esp', 10, 20)] });
yes('matching mods (case-insensitive name) are ok', ok.kind === 'ok');
yes('ok has no screen notice', screenNoticeForEval(ok, false) === null);

const tooFew = evaluateLoadOrder(lists([mod('A.esp', 1, 1)]), {
  mods: [mod('A.esp', 1, 1), mod('B.esp', 2, 2)],
});
yes('fewer client mods is tooFewClientMods', tooFew.kind === 'tooFewClientMods');
yes(
  'tooFew uses LOAD ORDER ERROR text',
  screenNoticeForEval(tooFew, false).text.indexOf('LOAD ORDER ERROR') === 0,
);

// --- light plugins (#1715) ---
const full = [mod('Skyrim.esm', 1, 1), mod('Thornswood-Content.esp', 3, 3)];
const light = [mod('MoreCraftableEquipment.esp', 4, 4), mod('KhisartinBeards.esp', 5, 5)];

const bothOk = evaluateLoadOrder(lists(full, light), { mods: full, light: light });
yes('the same full and light lists are ok', bothOk.kind === 'ok');

const lightSwapped = evaluateLoadOrder(lists(full, [light[1], light[0]]), {
  mods: full,
  light: light,
});
yes(
  'light plugins in another order are a light list mismatch at both places',
  lightSwapped.kind === 'mismatch' &&
    lightSwapped.list === 'light' &&
    JSON.stringify(lightSwapped.indices) === '[0,1]',
);
yes(
  'a light list mismatch says LOAD ORDER ERROR',
  screenNoticeForEval(lightSwapped, false).text.indexOf('LOAD ORDER ERROR') === 0,
);

const lightMissing = evaluateLoadOrder(lists(full, [light[0]]), { mods: full, light: light });
yes(
  'a missing light plugin is tooFewClientMods on the light list',
  lightMissing.kind === 'tooFewClientMods' &&
    lightMissing.list === 'light' &&
    lightMissing.serverCount === 2 &&
    lightMissing.clientCount === 1,
);

const fullFirst = evaluateLoadOrder(lists([full[1], full[0]], [light[1]]), {
  mods: full,
  light: light,
});
yes(
  'a full list mismatch is reported before the light list is looked at',
  fullFirst.kind === 'mismatch' && fullFirst.list === 'full',
);

const oldServer = evaluateLoadOrder(lists(full, light), { mods: full });
yes('a server manifest with no light list compares the full list only', oldServer.kind === 'ok');

// --- TypeScript sources lock the same wording and lists ---
const checkTs = fs.readFileSync(path.join(ROOT, 'src/services/services/loadOrderCheck.ts'), 'utf8');
const settingsTs = fs.readFileSync(path.join(ROOT, 'src/services/services/settingsService.ts'), 'utf8');
const verifyTs = fs.readFileSync(
  path.join(ROOT, 'src/services/services/loadOrderVerificationService.ts'),
  'utf8',
);
const manifestTs = fs.readFileSync(path.join(ROOT, 'src/services/messages_http/serverManifest.ts'), 'utf8');

yes(
  'loadOrderCheck.ts names the unreachable notice',
  checkTs.indexOf('The server did not answer.') !== -1 &&
    checkTs.indexOf('Load order could not be checked.') !== -1 &&
    checkTs.indexOf('LOAD ORDER ERROR') !== -1,
);
yes(
  'getServerMods return type allows null',
  /getServerMods\(\):\s*Promise<ServerMods\s*\|\s*null>/.test(settingsTs),
);
yes(
  'getServerMods returns null after retries',
  /Unreachable after retries[\s\S]*return null;/.test(settingsTs),
);
yes(
  'getServerMods passes the manifest light list on',
  /light:\s*manifest\.light/.test(settingsTs) && /light\?:\s*Mod\[\]/.test(manifestTs),
);
yes(
  'verifyLoadOrder imports evaluateLoadOrder',
  verifyTs.indexOf('evaluateLoadOrder') !== -1 && verifyTs.indexOf("result.kind === 'unreachable'") !== -1,
);
yes(
  'verifyLoadOrder reads the light plugins from Game.getLightModName',
  /Game\.getLightModCount,\s*Game\.getLightModName/.test(verifyTs),
);

// Execute the actual verification method with controlled runtime/network
// dependencies. Every exception must remain a warning, and a real measured
// mismatch must still reach the red error notice.
const ts = require('typescript');
const parsed = ts.createSourceFile('verify.ts', verifyTs, ts.ScriptTarget.Latest, true);
const verifierClass = parsed.statements.find(ts.isClassDeclaration);
function method(name, env) {
  const member = verifierClass.members.find(m => m.name?.getText(parsed) === name);
  const out = ts.transpileModule(`class Test { ${member.getText(parsed)} }`, {
    compilerOptions:{target:ts.ScriptTarget.ES2020}
  }).outputText;
  return new Function(...Object.keys(env), out+`\nreturn Test.prototype.${name};`)(...Object.values(env));
}
(async()=>{
  const messages=[],read=[];
  const getFileInfoSafe = method('getFileInfoSafe',{logTrace(){}});
  const measure = method('enumerateClientMods',{isStorefrontPlugin});
  const readFixture = {sp:{getFileInfo(name){read.push(name);throw new Error('unreadable');}},getFileInfoSafe};
  const names=['Skyrim.esm','Custom.esp'];
  const values=measure.call(readFixture,()=>names.length,i=>names[i]);
  yes('official files are never unnecessarily read and local errors remain unmeasured',JSON.stringify(read)===JSON.stringify(['Custom.esp']) && values.every(x=>x.size===0));
  const printed=[];
  const verify = method('verifyLoadOrder',{evaluateLoadOrder,screenNoticeForEval,SettingsService:{},printConsole(line){printed.push(String(line));}});
  const printOnlyIn = method('printOnlyIn',{printConsole(line){printed.push(line);}});
  const fixture={resetText(){},getClientMods:()=>lists([mod('Custom.esp',10,2)]),printOnlyIn,
    updateText(text,color){messages.push({text,color});},sp:{settings:{'skymp5-client':{}}},
    controller:{lookupListener:()=>({getServerMods:()=>Promise.resolve({mods:[mod('Custom.esp',10,3)]})})}};
  await verify.call(fixture);
  yes('actual service shows red for a definite measured mismatch',messages.at(-1).color[1]===0);
  yes('and the log names the plugin that does not match',printed.length===3 && /does not match/.test(printed[0]) && printed[2].includes('Custom.esp'));
  // Thornswood #10741: the two whole lists were written at every entry.
  printed.length=0;
  fixture.controller.lookupListener=()=>({getServerMods:()=>Promise.resolve({mods:[mod('Custom.esp',10,2)]})});
  await verify.call(fixture);
  yes('a load order that matches writes nothing in the log',printed.length===0);
  fixture.controller.lookupListener=()=>({getServerMods:()=>Promise.resolve({mods:[mod('Other.esp',1,1),mod('Custom.esp',10,2)]})});
  await verify.call(fixture);
  yes('a missing plugin is the only one written, beside the two counts',printed.length===2 && /2 full plugins, we have 1/.test(printed[0]) && /^Only the server has: #0 .*Other\.esp/.test(printed[1]));
  fixture.controller.lookupListener=()=>({getServerMods:()=>Promise.reject(new Error('request unavailable'))});
  await verify.call(fixture);
  yes('HTTP failure is yellow in the actual service',messages.at(-1).color[1]===255 && !messages.at(-1).text.includes('LOAD ORDER ERROR'));
  fixture.getClientMods=()=>{throw new Error('plugin enumeration unavailable');};
  await verify.call(fixture);
  yes('synchronous local enumeration failure is caught and yellow',messages.at(-1).color[1]===255);
  console.log('');
  console.log(pass + ' passed, ' + fail + ' failed');
  process.exit(fail ? 1 : 0);
})().catch(err=>{console.error(err);process.exit(1);});
