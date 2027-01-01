'use strict';
// Thornswood #6200: the start is measured up to the game's data load. On
// 26 Nov 2026 the page drew nine seconds before the data load, and no cursor
// can come up before it. These checks read the source, since the trace runs
// inside the game: that it starts on the main thread at the plugin's load,
// marks every SKSE message, goes on past the data load to the plugins'
// first tick (#7763: on some starts the game read no mouse for up to 3 s
// after the data load) and stops there, and never takes a lock
// or writes a line while a thread is stopped for a look, and that the
// game's busiest other threads are looked at too (27 Nov: the load runs on
// them, not on the main thread), and that every line also goes to the
// trace's own small file, which the launcher can send whole.
const fs = require('node:fs'), path = require('node:path');
const dir = path.join(__dirname, '../../../skyrim-platform/src/platform_se/skyrim_platform');
const src = fs.readFileSync(path.join(dir, 'LoadTrace.cpp'), 'utf8');
const main = fs.readFileSync(path.join(dir, 'main.cpp'), 'utf8');
const tick = fs.readFileSync(path.join(dir, 'TickHandler.h'), 'utf8');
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

const load = code(body(main, 'SKSEPlugin_Load_Impl(const SKSE::LoadInterface* skse)'));
check('the trace starts in the plugin\'s load, after SKSE is set up',
      load.indexOf('LoadTrace::Start();') > load.indexOf('SKSE::Init(skse);') &&
      load.indexOf('SKSE::Init(skse);') >= 0);
check('  and sees every SKSE message before the handlers run',
      /RegisterListener\(\s*\[\]\(SKSE::MessagingInterface::Message\* a_msg\) \{\s*LoadTrace::Mark\(a_msg->type\);/.test(load));
const furniture = code(body(src, 'void LoadTrace::MarkFurnitureProtection(bool endInteraction, bool clearSets)'));
check('records whether both furniture protections installed in the retained startup trace',
      /const bool endInteraction = InteractionLoadCancel::Install\(\);/.test(load) &&
      /const bool clearSets = FurnitureLoadClear::Install\(\);/.test(load) &&
      /LoadTrace::MarkFurnitureProtection\(endInteraction, clearSets\);/.test(load) &&
      /Say\("\[load\] furniture animation protection: ending an interaction \{\}, "\s*"clearing an actor's sets \{\}",\s*endInteraction \? "installed" : "unavailable",\s*clearSets \? "installed" : "unavailable"\);/.test(furniture));

const look = code(body(src, 'bool StoppedContext(HANDLE thread, CONTEXT& context)'));
const suspend = look.indexOf('SuspendThread(thread)');
const resume = look.indexOf('ResumeThread(thread)');
const between = look.slice(suspend, resume);
check('a look stops one thread and lets it go again', suspend >= 0 && resume > suspend);
check('  with only the context read while it is stopped',
      /GetThreadContext\(thread, &context\)/.test(between) &&
      !/lock|logger|ModuleOf|GetModuleHandle|new |std::string|push_back/.test(between));
check('  and no other place stops a thread', (src.match(/SuspendThread\(/g) || []).length === 1);
check('  and both looks, where a thread is and the main thread\'s frames, go through it',
      /StoppedContext\(thread, context\)/.test(code(body(src, 'bool ThreadAt(HANDLE thread, uint64_t& rip)'))) &&
      /StoppedContext\(g_mainThread, context\)/.test(code(body(src, 'std::vector<std::string> MainFrames()'))));

const sample = code(body(src, 'void Sample()'));
check('a full second of no main-thread CPU names a changed wait stack or reports missing frames once per launch',
      /bool reportedMissingStack = false;\s*OtherThreads\(lastCpuMs, hot\);\s*while \(!g_ended\)/.test(sample) &&
      /if \(now - lineSince >= kLineEvery\)[\s\S]*?if \(at\.mainCpuMs == lineAt\.mainCpuMs\) \{\s*auto frames = MainFrames\(\);\s*if \(frames\.empty\(\)\) \{\s*if \(!reportedMissingStack\) \{\s*Say\("\[load\]   the main thread waited, stack unavailable"\);\s*reportedMissingStack = true;/.test(sample) &&
      /else if \(frames != lastFrames\) \{[\s\S]*?Say\("\[load\]   the main thread waits in \{\}", chain\);\s*lastFrames = std::move\(frames\);/.test(sample));
check('the main thread\'s module is named after it runs again',
      sample.indexOf('ThreadAt(g_mainThread, rip)') >= 0 &&
      sample.indexOf('Place(read, rip') > sample.indexOf('ThreadAt(g_mainThread, rip)'));
check('  and each other thread\'s after it runs again',
      sample.indexOf('ThreadAt(h.handle, at)') >= 0 &&
      sample.indexOf('Place(got, at') > sample.indexOf('ThreadAt(h.handle, at)'));
const others = code(body(src, 'std::vector<std::pair<DWORD, uint64_t>> OtherThreads('));
check('the busiest other threads are found and named with nothing stopped',
      /CreateToolhelp32Snapshot\(TH32CS_SNAPTHREAD, 0\)/.test(others) &&
      /NameOf\(entry\.th32ThreadID, thread\)/.test(others) && !/ThreadAt|SuspendThread/.test(others));
check('  never the main thread or the sampler itself',
      /entry\.th32ThreadID == self \|\| entry\.th32ThreadID == g_mainThreadId/.test(others));
check('  and every handle it opens is closed again',
      /CloseHandle\(h\.handle\)/.test(others) && /CloseHandle\(thread\)/.test(others) &&
      /CloseHandle\(snapshot\)/.test(others) && /CloseHandle\(h\.handle\)/.test(sample));
check('the sampler runs until the plugins\' first tick, then writes the totals',
      /while \(!g_ended\)/.test(sample) && sample.indexOf('Report(ended') > sample.indexOf('while (!g_ended)') &&
      !/g_dataLoaded/.test(sample));

const mark = code(body(src, 'void LoadTrace::Mark(uint32_t skseMessageType)'));
check('the data load\'s message starts its own step and keeps the trace going',
      /if \(skseMessageType == kDataLoaded\) \{\s*g_dataLoadedAt = now;\s*g_dataLoaded = true;\s*\}/.test(mark) &&
      mark.indexOf('g_phases.push_back(') > mark.indexOf('g_dataLoaded = true;') &&
      !/g_ended/.test(mark) && /constexpr uint32_t kDataLoaded = 8;/.test(src));
check('  and no message is marked after it', /if \(!g_mainThread \|\| g_dataLoaded\)/.test(mark));
const first = code(body(src, 'void LoadTrace::FirstTick()'));
check('the plugins\' first tick after the data load ends it, once',
      /if \(!g_mainThread \|\| !g_dataLoaded \|\| g_ended\) \{\s*return;\s*\}/.test(first) &&
      first.indexOf('g_ended = true;') > first.indexOf('Say(') && first.indexOf('Say(') >= 0);
const onTick = code(body(tick, 'const std::function<void()> onTick = []'));
check('  and that tick is the first thing the plugins\' task does on the main thread',
      /^\{\s*LoadTrace::FirstTick\(\);/.test(onTick) && /#include "LoadTrace\.h"/.test(tick));
check('the totals give the time to the data load and to the first tick',
      /Since\(g_started, g_dataLoadedAt\), Since\(g_started, ended\)/.test(code(body(src, 'void Report('))));
const step = code(body(src, 'void LoadTrace::StartupStep('));
const finished = code(body(src, 'void LoadTrace::FirstTickDone()'));
const platform = code(fs.readFileSync(path.join(dir, 'SkyrimPlatform.cpp'), 'utf8'));
check('only the first tick records the wait for plugin work in the small startup log',
      /if \(!g_dataLoaded \|\| g_firstTickDone\)\s*return;/.test(step) &&
      /Since\(g_dataLoadedAt, Clock::now\(\)\)/.test(step) &&
      /if \(!g_ended \|\| g_firstTickDone\)\s*return;\s*g_firstTickDone = true;\s*Say\(/.test(finished));
check('measure the data handlers, game task, worker and completed tick separately',
      /HandleSkseMessage\(a_msg\);\s*if \(a_msg->type == SKSE::MessagingInterface::kDataLoaded\)\s*LoadTrace::StartupStep/.test(load) &&
      /LoadTrace::StartupStep\([^)]+\);\s*_taskInterface->AddTask\(onTick\)/.test(tick) &&
      /LoadTrace::StartupStep\([^)]+\);\s*auto engine = pImpl->commonExecutionListener->GetJsEngine/.test(platform) &&
      /PushAndWait\([\s\S]*?LoadTrace::StartupStep\([^)]+\);[\s\S]*?JsTick\(env, false\);[\s\S]*?TESModPlatform::Update\(\);\s*LoadTrace::FirstTickDone\(\);/.test(onTick));
check('separate returning from JS, waking the game thread and finishing the native update',
      /JsTick\(env, false\);\s*LoadTrace::StartupStep\("the JavaScript tick returned"\);\s*\}\);\s*LoadTrace::StartupStep\("the game finished waiting for the worker"\);\s*TESModPlatform::Update\(\);\s*LoadTrace::FirstTickDone\(\);/.test(onTick));
check('the startup log separates native exports from running the first plugin',
      /if \(!exportsThisLoad\) \{\s*if \(tickId == 1\)\s*LoadTrace::StartupStep[\s\S]*?addNativeExports\('skyrimPlatform'[\s\S]*?if \(tickId == 1\)\s*LoadTrace::StartupStep[\s\S]*?engine->RunScript\(env, scriptSrc/.test(platform) &&
      /LoadTrace::StartupStep\("starting the plugin files"\);[\s\S]*?LoadFiles\([\s\S]*?LoadTrace::StartupStep\("the startup plugins returned"\);/.test(platform));
const say = code(body(src, 'void Say(fmt::format_string<Args...> format, Args&&... args)'));
check('each line goes to the log and to the trace\'s own file',
      /logger::info\("\{\}", line\)/.test(say) && /fprintf\(f, /.test(say) && /fflush\(f\)/.test(say) &&
      /fopen_s\(&f, "Data\\\\Platform\\\\thornswood-load\.log", "w"\)/.test(src));
check('  and nothing else writes a line', (src.match(/logger::info\(/g) || []).length === 1);
check('each line it writes starts with [load]',
      (src.match(/Say\("([^"]*)"/g) || []).every((l) => l.startsWith('Say("[load]')) &&
      (src.match(/\bSay\(/g) || []).length === (src.match(/\bSay\("\[load\]/g) || []).length +
        (src.match(/\bSay\(\s*\n\s*"\[load\]/g) || []).length + 1);

if (failed) { console.log(failed + ' check(s) failed'); process.exitCode = 1; }
