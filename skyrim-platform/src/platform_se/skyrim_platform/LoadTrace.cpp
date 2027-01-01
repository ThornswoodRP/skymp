// TEMPORARY Thornswood #7763, #8888: where the game's start goes
#include "LoadTrace.h"

#include <Windows.h>

#include <TlHelp32.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

// THORNSWOOD PATCH (#6200): LoadTrace.h says what this measures and why.
namespace {
using Clock = std::chrono::steady_clock;

constexpr auto kSampleEvery = std::chrono::milliseconds(10);
constexpr auto kLineEvery = std::chrono::milliseconds(1000);
constexpr size_t kTopModules = 12;
constexpr size_t kTopGamePlaces = 10;
constexpr size_t kTopFiles = 15;
// The other threads looked at between two lines: the busiest of the line
// before. The 27 Nov start showed the main thread barely in SkyrimSE.exe
// while the game used 2.6 processors, so the load runs on others.
constexpr size_t kHotThreads = 4;
constexpr size_t kTopThreads = 6;
constexpr size_t kTopThreadModules = 5;
constexpr size_t kTopThreadPlaces = 6;
constexpr uint32_t kDataLoaded = 8;
// The frames named when the main thread waits a whole line (#8888).
constexpr size_t kWaitFrames = 24;

struct Totals
{
  uint64_t mainCpuMs = 0;
  uint64_t gameCpuMs = 0;
  uint64_t readBytes = 0;
  uint64_t readOps = 0;
};

// One of the game's other threads, over one phase.
struct ThreadUse
{
  uint64_t cpuMs = 0;
  uint32_t samples = 0;
  std::map<std::string, uint32_t> modules;
  std::map<uint64_t, uint32_t> gamePlaces;
};

struct Phase
{
  std::string name;
  Clock::time_point began;
  Totals atStart;
  std::map<std::string, uint32_t> modules;
  std::map<uint64_t, uint32_t> gamePlaces;
  uint32_t samples = 0;
  uint32_t readingFiles = 0;
  std::map<DWORD, ThreadUse> threads;
};

// What a thread is: its name, if it was given one, and the module it was
// started in.
struct ThreadName
{
  std::string name;
  std::string startedIn;
};

struct HotThread
{
  DWORD id = 0;
  HANDLE handle = nullptr;
};

HANDLE g_mainThread = nullptr;
DWORD g_mainThreadId = 0;
HMODULE g_game = nullptr;
Clock::time_point g_started;
std::atomic<bool> g_dataLoaded = false;
// Set at the plugins' first tick, which ends the trace (#7763).
std::atomic<bool> g_ended = false;
std::atomic<bool> g_firstTickDone = false;
// When the data load came, written before g_dataLoaded is set.
Clock::time_point g_dataLoadedAt;
std::mutex g_mutex;
std::vector<Phase> g_phases;
std::unordered_map<DWORD, ThreadName> g_threadNames;

std::mutex g_fileMutex;

// The trace's own file, Data\Platform\thornswood-load.log, beside the
// plugin logs. The launcher sends a session's logs when it ends, but only
// the tail of skyrim-platform.log, and the start is at its head: this file
// holds the start alone, so every session on Dev brings its trace.
FILE* LoadLog()
{
  static FILE* f = nullptr;
  static bool tried = false;
  if (!tried) {
    tried = true;
    fopen_s(&f, "Data\\Platform\\thornswood-load.log", "w");
  }
  return f;
}

// One line of the trace, in skyrim-platform.log and in the trace's own file,
// with the clock the Skyrim Platform log uses.
template <class... Args>
void Say(fmt::format_string<Args...> format, Args&&... args)
{
  const std::string line = fmt::format(format, std::forward<Args>(args)...);
  logger::info("{}", line);
  std::lock_guard lock(g_fileMutex);
  if (FILE* f = LoadLog()) {
    SYSTEMTIME t;
    GetLocalTime(&t);
    fprintf(f, "[%02u:%02u:%02u:%03u] %s\n", t.wHour, t.wMinute, t.wSecond,
            t.wMilliseconds, line.c_str());
    fflush(f);
  }
}

uint64_t Ms(const FILETIME& t)
{
  ULARGE_INTEGER v;
  v.LowPart = t.dwLowDateTime;
  v.HighPart = t.dwHighDateTime;
  return v.QuadPart / 10000;
}

Totals Now()
{
  Totals t;
  FILETIME created, exited, kernel, user;
  if (GetThreadTimes(g_mainThread, &created, &exited, &kernel, &user)) {
    t.mainCpuMs = Ms(kernel) + Ms(user);
  }
  if (GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel,
                      &user)) {
    t.gameCpuMs = Ms(kernel) + Ms(user);
  }
  IO_COUNTERS io{};
  if (GetProcessIoCounters(GetCurrentProcess(), &io)) {
    t.readBytes = io.ReadTransferCount;
    t.readOps = io.ReadOperationCount;
  }
  return t;
}

long long Since(Clock::time_point from, Clock::time_point to)
{
  return std::chrono::duration_cast<std::chrono::milliseconds>(to - from)
    .count();
}

const char* MessageName(uint32_t type)
{
  switch (type) {
    case 0:
      return "post load";
    case 1:
      return "post post load";
    case 2:
      return "pre load game";
    case 3:
      return "post load game";
    case 4:
      return "save game";
    case 5:
      return "delete game";
    case 6:
      return "input loaded";
    case 7:
      return "new game";
    case 8:
      return "data loaded";
  }
  return "other";
}

// A thread's registers, read while it is stopped for that one read. This is
// the only place a thread is stopped. Nothing that can take a lock runs
// while it is stopped, so it cannot be left waiting on this thread.
bool StoppedContext(HANDLE thread, CONTEXT& context)
{
  if (SuspendThread(thread) == static_cast<DWORD>(-1)) {
    return false;
  }
  const bool read = GetThreadContext(thread, &context) != 0;
  ResumeThread(thread);
  return read;
}

// Where a thread is: its instruction pointer.
bool ThreadAt(HANDLE thread, uint64_t& rip)
{
  CONTEXT context{};
  context.ContextFlags = CONTEXT_CONTROL;
  const bool read = StoppedContext(thread, context);
  rip = read ? context.Rip : 0;
  return read;
}

std::string ModuleOf(uint64_t rip, HMODULE& module)
{
  static std::unordered_map<HMODULE, std::string> names;
  module = nullptr;
  if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                            GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                          reinterpret_cast<LPCWSTR>(rip), &module)) {
    return "outside any module";
  }
  auto found = names.find(module);
  if (found != names.end()) {
    return found->second;
  }
  char path[MAX_PATH] = {};
  GetModuleFileNameA(module, path, MAX_PATH);
  const char* slash = std::strrchr(path, '\\');
  std::string name = slash ? slash + 1 : path;
  names[module] = name;
  return name;
}

// THORNSWOOD PATCH (Thornswood #8888): what the main thread waits in. On One
// on 13 Dec 2026 (run 20261213-114302) the main thread used no processor at
// all from 19.7 s after the plugin's load, before the data load, for the
// four and a half minutes until the game closed, and every look found it in
// ntdll.dll: in a wait, which the module alone cannot name. So when the main
// thread used no processor over a whole line, its frames are read once and
// written as module and offset, outermost last, each time they differ from
// the last written. The offsets in SkyrimSE.exe are read with the address
// library offline; nothing here looks a name up.

// The main thread's stack bounds, from its own thread block: an unwound
// frame outside them is not one of its frames.
bool MainStack(uint64_t& low, uint64_t& high)
{
  struct BasicInformation
  {
    LONG exitStatus;
    PVOID teb;
    HANDLE clientProcess;
    HANDLE clientThread;
    ULONG_PTR affinity;
    LONG priority;
    LONG basePriority;
  };
  using QueryFn = LONG(WINAPI*)(HANDLE, ULONG, PVOID, ULONG, PULONG);
  static const auto query = reinterpret_cast<QueryFn>(GetProcAddress(
    GetModuleHandleW(L"ntdll.dll"), "NtQueryInformationThread"));
  BasicInformation info{};
  // ThreadBasicInformation, 0.
  if (!query || query(g_mainThread, 0, &info, sizeof(info), nullptr) < 0 ||
      !info.teb) {
    return false;
  }
  const NT_TIB* tib = static_cast<const NT_TIB*>(info.teb);
  low = reinterpret_cast<uint64_t>(tib->StackLimit);
  high = reinterpret_cast<uint64_t>(tib->StackBase);
  return low && high > low;
}

// The return addresses from a context, by the images' own unwind data. It
// runs after the thread is let go, so no lock the thread might hold is
// asked for while it is stopped; the thread is waiting, and a frame read
// as it wakes is stopped by the stack bounds or the guard. Plain C, so the
// guard can catch a read that faults.
size_t Unwind(CONTEXT* context, uint64_t low, uint64_t high, uint64_t* frames,
              size_t most)
{
  size_t n = 0;
  __try {
    while (n < most && context->Rip) {
      frames[n++] = context->Rip;
      DWORD64 imageBase = 0;
      PRUNTIME_FUNCTION function =
        RtlLookupFunctionEntry(context->Rip, &imageBase, nullptr);
      if (function) {
        PVOID handlerData = nullptr;
        DWORD64 establisher = 0;
        RtlVirtualUnwind(UNW_FLAG_NHANDLER, imageBase, context->Rip, function,
                         context, &handlerData, &establisher, nullptr);
      } else {
        // A function with no unwind data leaves its return address at the
        // top of the stack.
        if (context->Rsp < low || context->Rsp + 8 > high) {
          break;
        }
        context->Rip = *reinterpret_cast<const DWORD64*>(context->Rsp);
        context->Rsp += 8;
      }
      if (context->Rsp < low || context->Rsp >= high) {
        break;
      }
    }
  } __except (EXCEPTION_EXECUTE_HANDLER) {
  }
  return n;
}

// The main thread's frames, as module+offset, innermost first.
std::vector<std::string> MainFrames()
{
  std::vector<std::string> named;
  uint64_t low = 0, high = 0;
  if (!MainStack(low, high)) {
    return named;
  }
  CONTEXT context{};
  context.ContextFlags = CONTEXT_CONTROL | CONTEXT_INTEGER;
  if (!StoppedContext(g_mainThread, context)) {
    return named;
  }
  uint64_t frames[kWaitFrames] = {};
  const size_t n = Unwind(&context, low, high, frames, kWaitFrames);
  for (size_t i = 0; i < n; ++i) {
    HMODULE module = nullptr;
    const std::string name = ModuleOf(frames[i], module);
    char at[48] = {};
    snprintf(at, sizeof(at), "+0x%llX",
             static_cast<unsigned long long>(
               frames[i] - (module ? reinterpret_cast<uint64_t>(module) : 0)));
    named.push_back(module ? name + at : std::string(at + 1));
  }
  return named;
}

// The module a look landed in, and its page of SkyrimSE.exe when it is
// there. Called once the thread runs again.
std::string Place(bool read, uint64_t rip, bool& inGame, uint64_t& gamePlace)
{
  inGame = false;
  gamePlace = 0;
  if (!read) {
    return "not readable";
  }
  HMODULE handle = nullptr;
  std::string module = ModuleOf(rip, handle);
  if (handle && handle == g_game) {
    inGame = true;
    gamePlace = (rip - reinterpret_cast<uint64_t>(g_game)) >> 12;
  }
  return module;
}

// A thread's name and the module it was started in, looked up once.
const ThreadName& NameOf(DWORD id, HANDLE thread)
{
  auto found = g_threadNames.find(id);
  if (found != g_threadNames.end()) {
    return found->second;
  }
  ThreadName name;
  using DescribeFn = HRESULT(WINAPI*)(HANDLE, PWSTR*);
  static const auto describe = reinterpret_cast<DescribeFn>(GetProcAddress(
    GetModuleHandleW(L"kernel32.dll"), "GetThreadDescription"));
  PWSTR wide = nullptr;
  if (describe && SUCCEEDED(describe(thread, &wide)) && wide) {
    char narrow[256] = {};
    WideCharToMultiByte(CP_UTF8, 0, wide, -1, narrow, sizeof(narrow) - 1,
                        nullptr, nullptr);
    name.name = narrow;
    LocalFree(wide);
  }
  // ThreadQuerySetWin32StartAddress, 9: where the thread began.
  using QueryFn = LONG(WINAPI*)(HANDLE, ULONG, PVOID, ULONG, PULONG);
  static const auto query = reinterpret_cast<QueryFn>(GetProcAddress(
    GetModuleHandleW(L"ntdll.dll"), "NtQueryInformationThread"));
  uint64_t start = 0;
  if (query && query(thread, 9, &start, sizeof(start), nullptr) >= 0 &&
      start) {
    HMODULE module = nullptr;
    name.startedIn = ModuleOf(start, module);
    if (module && module == g_game) {
      char at[32] = {};
      snprintf(at, sizeof(at), " +0x%llX",
               static_cast<unsigned long long>(
                 start - reinterpret_cast<uint64_t>(g_game)));
      name.startedIn += at;
    }
  } else {
    name.startedIn = "an unknown place";
  }
  return g_threadNames.emplace(id, std::move(name)).first->second;
}

std::string Describe(DWORD id)
{
  auto found = g_threadNames.find(id);
  if (found == g_threadNames.end()) {
    return "thread " + std::to_string(id);
  }
  std::string text = "thread " + std::to_string(id);
  if (!found->second.name.empty()) {
    text += " \"" + found->second.name + "\"";
  }
  return text + " started in " + found->second.startedIn;
}

// Each of the game's other threads and the processor it used since the last
// call. The handles of the busiest stay open for the looks until the next
// call; the rest are closed.
std::vector<std::pair<DWORD, uint64_t>> OtherThreads(
  std::unordered_map<DWORD, uint64_t>& lastCpuMs, std::vector<HotThread>& hot)
{
  for (const HotThread& h : hot) {
    CloseHandle(h.handle);
  }
  hot.clear();
  std::vector<std::pair<DWORD, uint64_t>> used;
  std::unordered_map<DWORD, HANDLE> handles;
  HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
  if (snapshot == INVALID_HANDLE_VALUE) {
    return used;
  }
  const DWORD process = GetCurrentProcessId();
  const DWORD self = GetCurrentThreadId();
  THREADENTRY32 entry{};
  entry.dwSize = sizeof(entry);
  for (BOOL more = Thread32First(snapshot, &entry); more;
       more = Thread32Next(snapshot, &entry)) {
    if (entry.th32OwnerProcessID != process ||
        entry.th32ThreadID == self || entry.th32ThreadID == g_mainThreadId) {
      continue;
    }
    HANDLE thread = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT |
                                 THREAD_QUERY_INFORMATION,
                               FALSE, entry.th32ThreadID);
    if (!thread) {
      continue;
    }
    FILETIME created, exited, kernel, user;
    if (!GetThreadTimes(thread, &created, &exited, &kernel, &user)) {
      CloseHandle(thread);
      continue;
    }
    const uint64_t cpu = Ms(kernel) + Ms(user);
    auto last = lastCpuMs.find(entry.th32ThreadID);
    const uint64_t since =
      last == lastCpuMs.end() ? cpu : cpu - std::min(cpu, last->second);
    lastCpuMs[entry.th32ThreadID] = cpu;
    NameOf(entry.th32ThreadID, thread);
    used.push_back({ entry.th32ThreadID, since });
    handles[entry.th32ThreadID] = thread;
  }
  CloseHandle(snapshot);
  std::sort(used.begin(), used.end(),
            [](const auto& a, const auto& b) { return a.second > b.second; });
  for (size_t i = 0; i < used.size(); ++i) {
    HANDLE thread = handles[used[i].first];
    if (i < kHotThreads && used[i].second > 0) {
      hot.push_back({ used[i].first, thread });
    } else {
      CloseHandle(thread);
    }
  }
  return used;
}

// The plugin file the game is reading now, or "" when it reads none.
std::string FileBeingRead(bool& reading)
{
  reading = false;
  auto dataHandler = RE::TESDataHandler::GetSingleton();
  if (!dataHandler) {
    return "";
  }
  reading = dataHandler->GetGeometryRuntimeData().loadingFiles;
  const RE::TESFile* file = dataHandler->activeFile;
  if (!file) {
    return "";
  }
  return std::string(file->fileName,
                     strnlen(file->fileName, sizeof(file->fileName)));
}

template <class Map>
std::vector<std::pair<typename Map::key_type, uint32_t>> Top(const Map& map,
                                                             size_t most)
{
  std::vector<std::pair<typename Map::key_type, uint32_t>> rows(map.begin(),
                                                                map.end());
  std::sort(rows.begin(), rows.end(),
            [](const auto& a, const auto& b) { return a.second > b.second; });
  if (rows.size() > most) {
    rows.resize(most);
  }
  return rows;
}

uint32_t Percent(uint32_t part, uint32_t whole)
{
  return whole ? part * 100 / whole : 0;
}

void ReportThreads(const Phase& phase)
{
  std::vector<std::pair<DWORD, const ThreadUse*>> rows;
  for (const auto& [id, use] : phase.threads) {
    rows.push_back({ id, &use });
  }
  std::sort(rows.begin(), rows.end(), [](const auto& a, const auto& b) {
    return a.second->cpuMs > b.second->cpuMs;
  });
  for (size_t i = 0; i < rows.size() && i < kTopThreads; ++i) {
    const ThreadUse& use = *rows[i].second;
    if (use.cpuMs == 0) {
      break;
    }
    Say("[load]   other {}: {} ms of processor, {} looks",
                 Describe(rows[i].first), use.cpuMs, use.samples);
    for (const auto& [name, count] : Top(use.modules, kTopThreadModules)) {
      Say("[load]     in {}: {}%", name, Percent(count, use.samples));
    }
    for (const auto& [page, count] : Top(use.gamePlaces, kTopThreadPlaces)) {
      Say("[load]     in SkyrimSE.exe at +0x{:X}: {}%", page << 12,
                   Percent(count, use.samples));
    }
  }
}

void Report(Clock::time_point ended, const Totals& atEnd,
            const std::map<std::string, long long>& fileMs)
{
  std::lock_guard lock(g_mutex);
  Say("[load] from the plugin's load to the game's data load: {} ms, and "
      "to the plugins' first tick: {} ms",
      Since(g_started, g_dataLoadedAt), Since(g_started, ended));
  for (size_t i = 0; i < g_phases.size(); ++i) {
    const Phase& phase = g_phases[i];
    const bool last = i + 1 == g_phases.size();
    const auto to = last ? ended : g_phases[i + 1].began;
    const Totals& end = last ? atEnd : g_phases[i + 1].atStart;
    const long long wall = Since(phase.began, to);
    Say(
      "[load] {}: {} ms, the main thread used {} ms of processor ({}%), the "
      "game {} ms over all its threads, read {:.1f} MB in {} reads; {} "
      "looks, {}% of them while the game was reading plugin files",
      phase.name, wall, end.mainCpuMs - phase.atStart.mainCpuMs,
      wall > 0 ? (end.mainCpuMs - phase.atStart.mainCpuMs) * 100 /
          static_cast<uint64_t>(wall)
               : 0,
      end.gameCpuMs - phase.atStart.gameCpuMs,
      (end.readBytes - phase.atStart.readBytes) / (1024.0 * 1024.0),
      end.readOps - phase.atStart.readOps, phase.samples,
      Percent(phase.readingFiles, phase.samples));
    for (const auto& [name, count] : Top(phase.modules, kTopModules)) {
      Say("[load]   main thread in {}: {}%", name,
                   Percent(count, phase.samples));
    }
    for (const auto& [page, count] : Top(phase.gamePlaces, kTopGamePlaces)) {
      Say("[load]   in SkyrimSE.exe at +0x{:X}: {}%", page << 12,
                   Percent(count, phase.samples));
    }
    ReportThreads(phase);
  }
  std::vector<std::pair<std::string, long long>> files(fileMs.begin(),
                                                       fileMs.end());
  long long all = 0;
  for (const auto& file : files) {
    all += file.second;
  }
  std::sort(files.begin(), files.end(),
            [](const auto& a, const auto& b) { return a.second > b.second; });
  if (files.empty()) {
    // The 27 Nov start: loadingFiles was set in 31% of the looks, yet
    // activeFile never named a file, so this game does not keep it while
    // it loads and the files' times cannot be told from it.
    Say("[load] the game never named the plugin file it was "
                 "reading (TESDataHandler's activeFile stayed empty), so "
                 "there are no times per plugin file");
    return;
  }
  Say("[load] {} plugin files read in {} ms in all; the slowest:",
               files.size(), all);
  for (size_t i = 0; i < files.size() && i < kTopFiles; ++i) {
    Say("[load]   {}: {} ms", files[i].first, files[i].second);
  }
}

void Sample()
{
  std::map<std::string, long long> fileMs;
  std::string file;
  auto fileSince = Clock::now();
  auto lineSince = Clock::now();
  Totals lineAt = Now();
  std::map<std::string, uint32_t> lineModules;
  std::unordered_map<DWORD, uint64_t> lastCpuMs;
  std::vector<HotThread> hot;
  std::map<DWORD, std::map<std::string, uint32_t>> lineThreadModules;
  std::vector<std::string> lastFrames;
  bool reportedMissingStack = false;
  OtherThreads(lastCpuMs, hot);

  while (!g_ended) {
    std::this_thread::sleep_for(kSampleEvery);
    const auto now = Clock::now();

    uint64_t rip = 0;
    bool inGame = false;
    uint64_t gamePlace = 0;
    const bool read = ThreadAt(g_mainThread, rip);
    const std::string module = Place(read, rip, inGame, gamePlace);

    // The busiest other threads, one look each, each let go before the next.
    struct Look
    {
      DWORD id;
      std::string module;
      bool inGame;
      uint64_t gamePlace;
    };
    std::vector<Look> looks;
    for (const HotThread& h : hot) {
      uint64_t at = 0;
      const bool got = ThreadAt(h.handle, at);
      Look look{ h.id, "", false, 0 };
      look.module = Place(got, at, look.inGame, look.gamePlace);
      looks.push_back(std::move(look));
    }

    bool reading = false;
    const std::string reads = FileBeingRead(reading);
    if (reads != file) {
      if (!file.empty()) {
        fileMs[file] += Since(fileSince, now);
      }
      file = reads;
      fileSince = now;
    }

    {
      std::lock_guard lock(g_mutex);
      if (!g_phases.empty()) {
        Phase& phase = g_phases.back();
        ++phase.samples;
        ++phase.modules[module];
        if (inGame) {
          ++phase.gamePlaces[gamePlace];
        }
        if (reading) {
          ++phase.readingFiles;
        }
        for (const Look& look : looks) {
          ThreadUse& use = phase.threads[look.id];
          ++use.samples;
          ++use.modules[look.module];
          if (look.inGame) {
            ++use.gamePlaces[look.gamePlace];
          }
        }
      }
    }
    ++lineModules[module];
    for (const Look& look : looks) {
      ++lineThreadModules[look.id][look.module];
    }

    if (now - lineSince >= kLineEvery) {
      const Totals at = Now();
      const auto mostly = Top(lineModules, 1);
      Say("[load] +{} ms: the main thread used {} ms of processor, "
                   "the game {} ms, read {:.1f} MB in {} reads, reading {}, "
                   "the main thread mostly in {}",
                   Since(g_started, now), at.mainCpuMs - lineAt.mainCpuMs,
                   at.gameCpuMs - lineAt.gameCpuMs,
                   (at.readBytes - lineAt.readBytes) / (1024.0 * 1024.0),
                   at.readOps - lineAt.readOps,
                   file.empty() ? std::string("no plugin file") : file,
                   mostly.empty() ? std::string("nothing") : mostly[0].first);
      if (at.mainCpuMs == lineAt.mainCpuMs) {
        auto frames = MainFrames();
        if (frames.empty()) {
          // Some suspended contexts cannot be unwound. Keep trying on
          // later samples but only report this once per launch.
          if (!reportedMissingStack) {
            Say("[load]   the main thread waited, stack unavailable");
            reportedMissingStack = true;
          }
        } else if (frames != lastFrames) {
          std::string chain;
          for (const std::string& frame : frames) {
            chain += (chain.empty() ? "" : " < ") + frame;
          }
          Say("[load]   the main thread waits in {}", chain);
          lastFrames = std::move(frames);
        }
      }
      for (const auto& [id, modules] : lineThreadModules) {
        const auto most = Top(modules, 1);
        Say("[load]   and {} was mostly in {}", Describe(id),
                     most.empty() ? std::string("nothing") : most[0].first);
      }
      const auto used = OtherThreads(lastCpuMs, hot);
      {
        std::lock_guard lock(g_mutex);
        if (!g_phases.empty()) {
          for (const auto& [id, ms] : used) {
            g_phases.back().threads[id].cpuMs += ms;
          }
        }
      }
      for (size_t i = 0; i < used.size() && i < kHotThreads; ++i) {
        if (used[i].second == 0) {
          break;
        }
        Say("[load]   {} used {} ms of processor",
                     Describe(used[i].first), used[i].second);
      }
      lineAt = at;
      lineSince = now;
      lineModules.clear();
      lineThreadModules.clear();
    }
  }

  const auto ended = Clock::now();
  if (!file.empty()) {
    fileMs[file] += Since(fileSince, ended);
  }
  {
    const auto used = OtherThreads(lastCpuMs, hot);
    std::lock_guard lock(g_mutex);
    if (!g_phases.empty()) {
      for (const auto& [id, ms] : used) {
        g_phases.back().threads[id].cpuMs += ms;
      }
    }
  }
  for (const HotThread& h : hot) {
    CloseHandle(h.handle);
  }
  Report(ended, Now(), fileMs);
}
}

void LoadTrace::Start()
{
  if (!DuplicateHandle(GetCurrentProcess(), GetCurrentThread(),
                       GetCurrentProcess(), &g_mainThread,
                       THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT |
                         THREAD_QUERY_INFORMATION,
                       FALSE, 0)) {
    Say("[load] the main thread could not be opened ({}), so the "
                 "start is not traced",
                 GetLastError());
    return;
  }
  g_mainThreadId = GetCurrentThreadId();
  g_game = GetModuleHandleW(nullptr);
  // Its address is looked up here, on the main thread, before the other
  // thread reads it.
  RE::TESDataHandler::GetSingleton();
  g_started = Clock::now();
  {
    std::lock_guard lock(g_mutex);
    g_phases.push_back({ "from the plugin's load", g_started, Now() });
  }
  std::thread(Sample).detach();
  Say("[load] tracing the start every {} ms until the plugins' first tick",
               kSampleEvery.count());
}

void LoadTrace::MarkFurnitureProtection(bool endInteraction, bool clearSets)
{
  Say("[load] furniture animation protection: ending an interaction {}, "
      "clearing an actor's sets {}",
      endInteraction ? "installed" : "unavailable",
      clearSets ? "installed" : "unavailable");
}

void LoadTrace::Mark(uint32_t skseMessageType)
{
  if (!g_mainThread || g_dataLoaded) {
    return;
  }
  const auto now = Clock::now();
  Say("[load] SKSE message {} ({}) at +{} ms", skseMessageType,
               MessageName(skseMessageType), Since(g_started, now));
  std::lock_guard lock(g_mutex);
  if (skseMessageType == kDataLoaded) {
    // The trace goes on to the plugins' first tick: on some starts the game
    // read no mouse for up to 3 s after the data load, and nothing was
    // measured there (#7763).
    g_dataLoadedAt = now;
    g_dataLoaded = true;
  }
  g_phases.push_back(
    { std::string("after ") + MessageName(skseMessageType), now, Now() });
}

void LoadTrace::FirstTick()
{
  if (!g_mainThread || !g_dataLoaded || g_ended) {
    return;
  }
  const auto now = Clock::now();
  Say("[load] the plugins' first tick at +{} ms, {} ms after the data load",
      Since(g_started, now), Since(g_dataLoadedAt, now));
  g_ended = true;
}

void LoadTrace::StartupStep(const char* step)
{
  if (!g_dataLoaded || g_firstTickDone)
    return;
  Say("[load] {} at {} ms after the data load", step,
      Since(g_dataLoadedAt, Clock::now()));
}

void LoadTrace::FirstTickDone()
{
  if (!g_ended || g_firstTickDone)
    return;
  g_firstTickDone = true;
  Say("[load] the first tick returned {} ms after the data load",
      Since(g_dataLoadedAt, Clock::now()));
}
// END TEMPORARY Thornswood #7763, #8888
