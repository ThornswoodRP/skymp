'use strict';
// Thornswood #6200: on 26 Nov 2026 the game's menu cursor came up at
// 1720,720 of 3440x1440 at the data load, and the page's first mouse move was
// at 0,0. What carried it there is not proven, so the first mouse read after
// the data load moves nothing and says what it held, and the reads after it
// and the game's acquiring of the mouse are written to the input log. These
// checks read the sources, since the hook needs DirectInput and the game.
const fs = require('node:fs'), path = require('node:path');
const src = path.join(__dirname, '../../../skyrim-platform/src');
const read = (f) => fs.readFileSync(path.join(src, f), 'utf8');
let failed = 0;
function check(name, ok) {
  console.log((ok ? 'PASS ' : 'FAIL ') + name);
  if (!ok) failed++;
}
function body(text, signature) {
  const at = text.indexOf(signature);
  if (at < 0) return '';
  const open = text.indexOf('{', at);
  let depth = 0;
  for (let i = open; i < text.length; i++) {
    if (text[i] === '{') depth++;
    else if (text[i] === '}' && --depth === 0) return text.slice(open, i + 1);
  }
  return '';
}
const code = (s) => s.replace(/\/\/[^\n]*/g, '').replace(/\/\*[\s\S]*?\*\//g, '');

const hook = read('tilted/hooks/DInputHook.cpp');
const header = read('tilted/hooks/DInputHook.hpp');
check('DInputHook says it can forget the mouse\'s motion', /static void ForgetMouseMotion\(\) noexcept;/.test(header));
check('  and doing so only marks the next read',
      /g_forgetMouseMotion = "the game's data loaded";/.test(code(body(hook, 'void DInputHook::ForgetMouseMotion() noexcept'))));
check('  as handing the game the cursor does (#10410)',
      /g_forgetMouseMotion = "the game was handed the cursor";/.test(code(body(hook, 'void DInputHook::SkipMouseMotion() noexcept'))));

const state = code(body(hook, 'FakeIDirectInputDevice8A::GetDeviceState('));
const drop = state.search(/g_forgetMouseMotion\.exchange\(nullptr\)/);
const handOff = state.indexOf('ProcessMouseData(motion)');
check('GetDeviceState drops the motion of one read once it is marked', drop >= 0 &&
      /motion\.x = motion\.y = motion\.wheel = 0;/.test(state));
check('  before the page or the game is handed it', drop >= 0 && handOff > drop);
check('  only for a mouse, after a successful usable read of the configured format',
      /GET_DIDEVICE_TYPE\(instanceInfo\.dwDevType\) == DI8DEVTYPE_MOUSE/.test(state) &&
      /StartMouse::Read read\(mouse, ret == DI_OK, m_mouseLayout\.load\(\), outData,\s*outDataLen\)/.test(state) &&
      /if \(!foreground && ret == DI_OK && outData && outDataLen\) \{[\s\S]*?memset\(outData, 0, outDataLen\);[\s\S]*?if \(!read\.Usable\(foreground\)\)\s*return ret;/.test(state.slice(0, drop)));
check('  keeping the buttons until they reach the page and masking only a checked packet',
      !/HideButtons|WriteBack/.test(state.slice(0, handOff)) &&
      /if \(DInputHook::ChromeFocus\(\)\)\s*motion\.HideButtons\(\);\s*read\.WriteBack\(\);/.test(state));
check('a failed SetDataFormat leaves the old layout, a custom one must match the offsets and object types',
      /if \(SUCCEEDED\(result\)\)\s*m_mouseLayout = MouseLayout\(a\);/.test(hook) &&
      /StartMouse::Layout\([\s\S]*?obj\.dwOfs != at[\s\S]*?GUID_XAxis[\s\S]*?DIDFT_BUTTON/.test(hook));
check('  and says how much it left out in the input log',
      /\[mouse\] the first read after %s held/.test(state));

const trace = state.search(/g_mouseReadsLeft\.fetch_sub\(1\)/);
check('the reads after the data load are written down', trace >= 0 &&
      /read %d after the data load: 0x%08lX, motion %ld,%ld/.test(hook));
check('  as the device gave them, before anything is zeroed or left out',
      trace >= 0 && trace < drop && trace < state.indexOf('minimisedAte++'));
check('  only for a mouse', /mouse && g_mouseReadsLeft > 0\s*\? g_mouseReadsLeft\.fetch_sub\(1\)/.test(state));
check('the game acquiring the mouse and letting go of it are written down',
      /TraceMouseAcquire\(m_pDevice, "acquired", hr, MouseMicros\(start\)\)/.test(hook) &&
      /TraceMouseAcquire\(m_pDevice, "let go of", hr, MouseMicros\(start\)\)/.test(hook) &&
      /DI8DEVTYPE_MOUSE/.test(body(hook, 'static void TraceMouseAcquire(')));
check('startup timings distinguish a delayed read, a lost-device acquire and the retry',
      /StartMouse::Poll\(\s*left > 0,[\s\S]*?IDirectInputDevice8_GetDeviceState[\s\S]*?Lost,[\s\S]*?IDirectInputDevice8_Acquire[\s\S]*?MouseMicros/.test(state) &&
      /poll\.first\), poll\.readUs\);\s*if \(poll\.retried\)[\s\S]*?reacquire 0x%08lX in %lld us, retry %lld us/.test(state));
const acquire = code(body(hook, 'static void TraceMouseAcquire('));
check('time device lookup separately from the bounded startup calls',
      /traceLookup = g_mouseReadsLeft > 0;[\s\S]*?traceLookup \? MouseClock::now\(\)[\s\S]*?GetDeviceInfo[\s\S]*?traceLookup && mouse \? MouseMicros\(lookupStart\) : 0;[\s\S]*?StartMouse::Poll/.test(state) &&
      /if \(traceLookup\)\s*fprintf\(f, ", device lookup %lld us", lookupUs\)/.test(state) &&
      /if \(g_mouseAcquiresLeft <= 0\)\s*return;[\s\S]*?lookupStart = MouseClock::now\(\);[\s\S]*?GetDeviceInfo[\s\S]*?lookupUs = MouseMicros\(lookupStart\);[\s\S]*?device lookup %lld us[\s\S]*?elapsed, lookupUs\)/.test(acquire));
const forgetBody = code(body(hook, 'void DInputHook::ForgetMouseMotion() noexcept'));
check('  and the data load starts both again', /g_mouseReadsLeft = MouseTraceReads;/.test(forgetBody) &&
      /g_mouseAcquiresLeft = MouseTraceAcquires;/.test(forgetBody));

const tilted = code(read('platform_se/skyrim_platform/BrowserApiTilted.cpp'));
const watch = body(tilted, 'void BrowserApiTilted::WatchMenus()');
const forget = watch.indexOf('CEFUtils::DInputHook::ForgetMouseMotion();');
check('WatchMenus, at the data load, has the next mouse read move nothing', forget >= 0);
check('  and nothing else forgets it', (code(hook + tilted).match(/ForgetMouseMotion\(\)/g) || []).length === 2);

if (failed) { console.log(failed + ' check(s) failed'); process.exitCode = 1; }
