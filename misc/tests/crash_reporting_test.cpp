// CrashReporting::Allow, which scam_native.node calls as node loads it
// (Thornswood #1267), against Windows itself: a process that crashes with
// the error mode node's libuv gives every node process leaves no dump even
// with LocalDumps armed for it, which is the box on 21 October, and the same
// crash after Allow leaves one.
//
//   crash-reporting-test <scratch folder>
//
// The crashes are this program run again with crash-as-node or
// crash-as-addon. Arming LocalDumps writes HKLM, which needs administrator:
// on GitHub's runners (CI set) it must work, elsewhere the crashes are
// skipped, saying so. The key it writes is this program's own and is removed
// afterwards.
#include "CrashReporting.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

#ifdef _WIN32
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  include <Windows.h>
#  include <tlhelp32.h>
#  include <werapi.h>
#endif

namespace fs = std::filesystem;

namespace {

int failed = 0;

void Check(bool value, const std::string& what)
{
  std::cout << (value ? "PASS  " : "FAIL  ") << what << "\n";
  if (!value) {
    ++failed;
  }
}

#ifdef _WIN32
// What libuv's uv__init sets in every node process (deps/uv/src/win/core.c,
// node v24.21.0).
constexpr UINT kLibuvErrorMode =
  SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX;

const wchar_t* kLocalDumps =
  L"SOFTWARE\\Microsoft\\Windows\\Windows Error Reporting\\LocalDumps\\"
  L"crash-reporting-test.exe";

[[noreturn]] void Crash()
{
  *static_cast<volatile int*>(nullptr) = 1;
  std::abort();
}

int Dumps(const fs::path& dir)
{
  int n = 0;
  std::error_code ec;
  for (const auto& entry : fs::directory_iterator(dir, ec)) {
    if (entry.path().extension() == ".dmp") {
      ++n;
    }
  }
  return n;
}

// The time now, or at `when`, in UTC to the millisecond.
std::string Utc(const FILETIME& when)
{
  SYSTEMTIME t{};
  FileTimeToSystemTime(&when, &t);
  char text[64];
  std::snprintf(text, sizeof(text), "%04u-%02u-%02u %02u:%02u:%02u.%03u UTC",
                unsigned(t.wYear), unsigned(t.wMonth), unsigned(t.wDay),
                unsigned(t.wHour), unsigned(t.wMinute), unsigned(t.wSecond),
                unsigned(t.wMilliseconds));
  return text;
}

std::string UtcNow()
{
  FILETIME now{};
  GetSystemTimeAsFileTime(&now);
  return Utc(now);
}

// Every file in a folder with its size and times, and when it was listed.
struct Listing
{
  std::string at;
  std::vector<std::string> lines;
};

Listing List(const fs::path& dir)
{
  Listing listing;
  listing.at = UtcNow();
  WIN32_FIND_DATAW found{};
  HANDLE find = FindFirstFileW((dir / L"*").c_str(), &found);
  if (find == INVALID_HANDLE_VALUE) {
    listing.lines.push_back("(could not list it, error " +
                            std::to_string(GetLastError()) + ")");
    return listing;
  }
  do {
    std::wstring name = found.cFileName;
    if (name == L"." || name == L"..") {
      continue;
    }
    ULONGLONG size =
      (static_cast<ULONGLONG>(found.nFileSizeHigh) << 32) | found.nFileSizeLow;
    listing.lines.push_back(fs::path(name).string() + "  " +
                            std::to_string(size) + " bytes  created " +
                            Utc(found.ftCreationTime) + "  written " +
                            Utc(found.ftLastWriteTime));
  } while (FindNextFileW(find, &found));
  FindClose(find);
  return listing;
}

void Print(const Listing& listing, const std::string& when)
{
  std::cout << "      LocalDumps " << when << ", listed at " << listing.at
            << ":\n";
  if (listing.lines.empty()) {
    std::cout << "        (no files)\n";
  }
  for (const auto& line : listing.lines) {
    std::cout << "        " << line << "\n";
  }
}

std::string Run(const std::string& command)
{
  std::string text;
  FILE* out = _popen(command.c_str(), "r");
  if (!out) {
    return text;
  }
  char buffer[512];
  while (fgets(buffer, sizeof(buffer), out)) {
    text += buffer;
  }
  _pclose(out);
  return text;
}

std::string Lower(std::string text)
{
  std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) {
    return static_cast<char>(std::tolower(c));
  });
  return text;
}

// wevtutil's text output split into its events ("Event[0]:", "Event[1]:"...).
std::vector<std::string> Events(const std::string& text)
{
  std::vector<std::string> events;
  size_t at = text.find("Event[");
  while (at != std::string::npos) {
    size_t next = text.find("Event[", at + 1);
    events.push_back(text.substr(at, next == std::string::npos
                                       ? std::string::npos
                                       : next - at));
    at = next;
  }
  return events;
}

// The value after "<label>" in an event's text, up to the end of its word.
std::string After(const std::string& event, const std::string& label)
{
  size_t at = Lower(event).find(Lower(label));
  if (at == std::string::npos) {
    return "";
  }
  at += label.size();
  size_t end = at;
  while (end < event.size() && !std::isspace(
                                 static_cast<unsigned char>(event[end]))) {
    ++end;
  }
  return event.substr(at, end - at);
}

// How long WER's own record of the report is looked for after the child
// ends. CMake passes it in and sets the test's time limit from it
// (unit/CMakeLists.txt), so the two cannot drift apart.
constexpr ULONGLONG kReportWindowMs = CRASH_REPORT_WINDOW_SECONDS * 1000ULL;

// Free space on the volume that holds `path`, in megabytes, or -1.
long long FreeMb(const fs::path& path)
{
  ULARGE_INTEGER free{};
  if (!GetDiskFreeSpaceExW(path.c_str(), &free, nullptr, nullptr)) {
    return -1;
  }
  return static_cast<long long>(free.QuadPart / (1024ULL * 1024ULL));
}

// A folder named by an environment variable, or empty.
fs::path FromEnv(const wchar_t* name)
{
  wchar_t value[MAX_PATH];
  DWORD n = GetEnvironmentVariableW(name, value, MAX_PATH);
  if (n == 0 || n >= MAX_PATH) {
    return {};
  }
  return fs::path(value);
}

// A Report.wer as text: WER writes it in UTF-16, little end first, with a
// byte order mark.
std::string ReadReportWer(const fs::path& file)
{
  HANDLE h = CreateFileW(file.c_str(), GENERIC_READ,
                         FILE_SHARE_READ | FILE_SHARE_WRITE |
                           FILE_SHARE_DELETE,
                         nullptr, OPEN_EXISTING, 0, nullptr);
  if (h == INVALID_HANDLE_VALUE) {
    return "";
  }
  std::string bytes;
  char buffer[4096];
  DWORD got = 0;
  while (ReadFile(h, buffer, sizeof(buffer), &got, nullptr) && got > 0) {
    bytes.append(buffer, got);
  }
  CloseHandle(h);
  size_t start = bytes.size() >= 2 && static_cast<unsigned char>(bytes[0]) ==
        0xFF && static_cast<unsigned char>(bytes[1]) == 0xFE
    ? 2
    : 0;
  std::wstring wide;
  for (size_t i = start; i + 1 < bytes.size(); i += 2) {
    wide.push_back(static_cast<wchar_t>(
      static_cast<unsigned char>(bytes[i]) |
      (static_cast<unsigned char>(bytes[i + 1]) << 8)));
  }
  int size = WideCharToMultiByte(CP_UTF8, 0, wide.data(),
                                 static_cast<int>(wide.size()), nullptr, 0,
                                 nullptr, nullptr);
  std::string text(size > 0 ? static_cast<size_t>(size) : 0, '\0');
  if (size > 0) {
    WideCharToMultiByte(CP_UTF8, 0, wide.data(),
                        static_cast<int>(wide.size()), text.data(), size,
                        nullptr, nullptr);
  }
  return text;
}

// The places WER keeps its reports: the machine's, and the user's the crash
// ran as.
std::vector<fs::path> WerReportFolders()
{
  std::vector<fs::path> folders;
  for (const wchar_t* root : { L"ProgramData", L"LOCALAPPDATA" }) {
    fs::path base = FromEnv(root);
    if (base.empty()) {
      continue;
    }
    for (const wchar_t* kind :
         { L"ReportArchive", L"ReportQueue", L"Temp" }) {
      folders.push_back(base / L"Microsoft" / L"Windows" / L"WER" / kind);
    }
  }
  return folders;
}

// The report folder whose Report.wer names `reportId`, and that file's
// text, or empty when none does yet.
fs::path FindReport(const std::string& reportId, std::string& text)
{
  std::string want = Lower(reportId);
  for (const auto& folder : WerReportFolders()) {
    std::error_code ec;
    for (const auto& entry : fs::directory_iterator(folder, ec)) {
      fs::path wer = entry.path() / L"Report.wer";
      if (!fs::exists(wer, ec)) {
        continue;
      }
      std::string found = ReadReportWer(wer);
      if (Lower(found).find(want) != std::string::npos) {
        text = found;
        return entry.path();
      }
    }
  }
  return {};
}

void PrintFolder(const std::string& name, const fs::path& dir)
{
  Listing listing = List(dir);
  std::cout << "      " << name << " (" << dir.string() << "), listed at "
            << listing.at << ":\n";
  if (listing.lines.empty()) {
    std::cout << "        (no files)\n";
  }
  for (const auto& line : listing.lines) {
    std::cout << "        " << line << "\n";
  }
}

// Every WerFault.exe and WerFaultSecure.exe running now, with its parent,
// when it started and its command line, which names the process it reports
// ("-p <pid>"). Thornswood #8428: on a miss WER logs event 1000 for the
// child and never writes the dump; a WerFault still running for the child
// when it has ended says WER is still working on it, none says it stopped.
struct Processes
{
  std::string at;
  std::vector<std::string> lines;
};

std::string CommandLineOf(HANDLE process)
{
  // NtQueryInformationProcess's ProcessCommandLineInformation (60), which
  // needs only PROCESS_QUERY_LIMITED_INFORMATION.
  using Query = LONG(NTAPI*)(HANDLE, ULONG, PVOID, ULONG, PULONG);
  static Query query = reinterpret_cast<Query>(GetProcAddress(
    GetModuleHandleW(L"ntdll.dll"), "NtQueryInformationProcess"));
  if (!query) {
    return "(ntdll has no NtQueryInformationProcess)";
  }
  struct Text
  {
    USHORT length;
    USHORT maximumLength;
    PWSTR buffer;
  };
  std::vector<unsigned char> data(4096);
  ULONG got = 0;
  LONG status = query(process, 60, data.data(),
                      static_cast<ULONG>(data.size()), &got);
  if (status < 0) {
    char text[64];
    std::snprintf(text, sizeof(text), "(not read, status 0x%08lX)",
                  static_cast<unsigned long>(status));
    return text;
  }
  const Text* line = reinterpret_cast<const Text*>(data.data());
  std::wstring wide(line->buffer, line->length / sizeof(wchar_t));
  int size = WideCharToMultiByte(CP_UTF8, 0, wide.data(),
                                 static_cast<int>(wide.size()), nullptr, 0,
                                 nullptr, nullptr);
  std::string out(size > 0 ? static_cast<size_t>(size) : 0, '\0');
  if (size > 0) {
    WideCharToMultiByte(CP_UTF8, 0, wide.data(),
                        static_cast<int>(wide.size()), out.data(), size,
                        nullptr, nullptr);
  }
  return out;
}

Processes WerProcesses()
{
  Processes found;
  found.at = UtcNow();
  HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
  if (snapshot == INVALID_HANDLE_VALUE) {
    found.lines.push_back("(no process list, error " +
                          std::to_string(GetLastError()) + ")");
    return found;
  }
  PROCESSENTRY32W entry{};
  entry.dwSize = sizeof(entry);
  for (BOOL more = Process32FirstW(snapshot, &entry); more;
       more = Process32NextW(snapshot, &entry)) {
    std::string name = Lower(fs::path(entry.szExeFile).string());
    if (name.rfind("werfault", 0) != 0) {
      continue;
    }
    std::string line = fs::path(entry.szExeFile).string() + "  process " +
      std::to_string(entry.th32ProcessID) + ", parent " +
      std::to_string(entry.th32ParentProcessID);
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE,
                                 entry.th32ProcessID);
    if (!process) {
      line += ", not opened (error " + std::to_string(GetLastError()) + ")";
    } else {
      FILETIME created{}, exited{}, kernel{}, user{};
      if (GetProcessTimes(process, &created, &exited, &kernel, &user)) {
        line += ", started " + Utc(created);
      }
      line += ", command line: " + CommandLineOf(process);
      CloseHandle(process);
    }
    found.lines.push_back(line);
  }
  CloseHandle(snapshot);
  return found;
}

void PrintProcesses(const Processes& found, const std::string& when)
{
  std::cout << "      WER's processes " << when << ", listed at " << found.at
            << ":\n";
  if (found.lines.empty()) {
    std::cout << "        (none)\n";
  }
  for (const auto& line : found.lines) {
    std::cout << "        " << line << "\n";
  }
}

// What WER's own event logs said in the last five minutes, and how WER and
// a postmortem debugger are set up on this machine (Thornswood #8428). The
// Application log's event 1000 is all the earlier readout had; these are the
// logs WER writes its own steps to, read from whichever of them this Windows
// has, so a miss shows whether WER gave up on the dump or never started it.
void PrintWerSetup()
{
  std::string channels = Run("wevtutil el 2>&1");
  std::istringstream names(channels);
  std::string name;
  bool any = false;
  while (std::getline(names, name)) {
    if (!name.empty() && name.back() == '\r') {
      name.pop_back();
    }
    std::string lower = Lower(name);
    if (lower.find("error reporting") == std::string::npos &&
        lower.find("wer-") == std::string::npos) {
      continue;
    }
    any = true;
    std::string command = "wevtutil qe \"" + name +
      "\" /rd:true /c:20 /f:text "
      "\"/q:*[System[TimeCreated[timediff(@SystemTime) <= 300000]]]\" 2>&1";
    std::string text = Run(command);
    std::cout << "      > " << command << "\n";
    if (text.empty()) {
      std::cout << "        (no events)\n";
    }
    std::istringstream lines(text);
    std::string line;
    while (std::getline(lines, line)) {
      std::cout << "        " << line << "\n";
    }
  }
  if (!any) {
    std::cout << "      no event log of WER's on this Windows (wevtutil el "
                 "names none)\n";
  }
  const char* keys[] = {
    "reg query \"HKLM\\SOFTWARE\\Microsoft\\Windows\\Windows Error "
    "Reporting\" /s 2>&1",
    "reg query \"HKLM\\SOFTWARE\\Policies\\Microsoft\\Windows\\Windows "
    "Error Reporting\" /s 2>&1",
    "reg query \"HKLM\\SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\"
    "AeDebug\" 2>&1"
  };
  for (const char* command : keys) {
    std::cout << "      > " << command << "\n";
    std::istringstream lines(Run(command));
    std::string line;
    while (std::getline(lines, line)) {
      std::cout << "        " << line << "\n";
    }
  }
}

// Thornswood #8428, measuring only. What the earlier measurement settled:
// on 20 Dec (a merge group run, 2:46 AM UTC) the test missed its dump again,
// and listed LocalDumps again 120 s later: still no file. So the dump is not
// written late; it is not written at all. Event 1001 was not logged for that
// report, and it is not logged on the runs that keep their dump either, so
// it says nothing and the 120 s wait for it is gone. Event 1000 is logged on
// both. What is left to read is what WER itself did with the report: the
// report folder WER keeps for that Report Id, its files (a dump it attached
// to the report, or none) and the Report.wer that describes it, the room on
// the dump folder's volume and the system's, and %LOCALAPPDATA%\CrashDumps,
// where LocalDumps writes when it cannot use its DumpFolder. Printed on
// every Windows run, so a miss can be set beside a pass. Nothing here changes
// what the test checks.
void FollowTheReport(DWORD pid, const fs::path& dir, ULONGLONG endedTick,
                     const Listing& atCount, const Processes& werAtCount)
{
  std::ostringstream hex;
  hex << "0x" << std::hex << pid;
  std::string faulting = Lower("Faulting process id: " + hex.str());

  std::string reportId;
  for (const auto& event : Events(
         Run("wevtutil qe Application /rd:true /c:20 /f:text "
             "\"/q:*[System[Provider[@Name='Application Error'] and "
             "(EventID=1000) and TimeCreated[timediff(@SystemTime) <= "
             "300000]]]\" 2>&1"))) {
    std::string lower = Lower(event);
    size_t at = lower.find(faulting);
    if (at == std::string::npos) {
      continue;
    }
    char next = at + faulting.size() < lower.size()
      ? lower[at + faulting.size()]
      : ' ';
    if (std::isxdigit(static_cast<unsigned char>(next))) {
      continue;
    }
    reportId = After(event, "Report Id: ");
    break;
  }
  std::cout << "      the child's Report Id (event 1000 for process "
            << hex.str() << "): "
            << (reportId.empty() ? std::string("not found") : reportId)
            << "\n";

  fs::path systemDrive = FromEnv(L"SystemDrive");
  std::cout << "      free space: " << FreeMb(dir) << " MB on the dump "
            << "folder's volume, " << FreeMb(systemDrive / L"\\")
            << " MB on " << systemDrive.string() << "\n";

  // WER writes the report's folder while it handles the crash, so it is
  // normally there when the child has ended; it is looked for until the
  // window ends, which only bounds this print.
  std::string text;
  fs::path report;
  ULONGLONG deadline = endedTick + kReportWindowMs;
  for (;;) {
    if (!reportId.empty()) {
      report = FindReport(reportId, text);
    }
    if (!report.empty() || reportId.empty() ||
        GetTickCount64() >= deadline) {
      break;
    }
    Sleep(500);
  }
  ULONGLONG waited = GetTickCount64() - endedTick;
  if (!report.empty()) {
    PrintFolder("WER's folder for that report, found " +
                  std::to_string(waited) + " ms after the child ended",
                report);
    std::cout << "      its Report.wer:\n";
    std::istringstream lines(text);
    std::string line;
    int shown = 0;
    while (std::getline(lines, line) && shown < 120) {
      if (!line.empty() && line.back() == '\r') {
        line.pop_back();
      }
      // The modules the process had loaded say nothing about the dump.
      if (line.rfind("LoadedModule[", 0) == 0) {
        continue;
      }
      std::cout << "        " << line << "\n";
      ++shown;
    }
  } else {
    std::cout << "      no report folder of WER's names that Report Id ("
              << waited << " ms after the child ended); the folders read:\n";
    for (const auto& folder : WerReportFolders()) {
      std::error_code ec;
      int n = 0;
      for (const auto& entry : fs::directory_iterator(folder, ec)) {
        (void)entry;
        ++n;
      }
      std::cout << "        " << folder.string() << ": "
                << (ec ? "could not be read" : std::to_string(n) + " entries")
                << "\n";
    }
  }

  Print(atCount, "when the test counted, straight after the child ended");
  Print(List(dir), "again after looking for WER's report");
  fs::path local = FromEnv(L"LOCALAPPDATA");
  if (!local.empty()) {
    PrintFolder("%LOCALAPPDATA%\\CrashDumps", local / L"CrashDumps");
  }
  PrintProcesses(werAtCount, "when the test counted");
  PrintProcesses(WerProcesses(), "after looking for WER's report");
  PrintWerSetup();
}

// A trace of every process, file and registry call on the machine while the
// crash after Allow runs, thrown away when the dump is there and kept when it
// is not (Thornswood #8428). WER leaves no dump about once in 170 builds and
// what it logs does not say why: event 1000 is written, WerFault.exe is gone
// and no report exists. Repeating the crash away from the build does not show
// it (3,447 crashes on two hosted runners on 23 and 27 Dec 2026, none missed,
// with WerSvc running or stopped, the machine idle or busy), so the trace is
// taken here, where it happens. The build's workflow keeps the file.
// On a CI machine only: a trace is of the whole machine.
class CrashTrace
{
public:
  explicit CrashTrace(const fs::path& folder)
    : file(folder / "crash-with-no-dump.etl")
  {
    if (GetEnvironmentVariableA("CI", nullptr, 0) == 0) {
      return;
    }
    std::error_code ec;
    fs::create_directories(folder, ec);
    fs::remove(file, ec);
    // Microsoft-Windows-Kernel-Process: process, image. -File: names,
    // creates, writes, deletes and how each ended. -Registry: opens, reads.
    fs::path providers = folder / "trace-providers.txt";
    {
      std::ofstream out(providers);
      out << "{22FB2CD6-0E7B-422B-A0C7-2FAD1FD0E716} 0x50 0x5\n"
             "{EDD08927-9CC4-4E65-B970-C2560FB5C289} 0x1EF0 0x5\n"
             "{70EB4F03-C1DE-4F73-A051-33D13D5413BD} 0x7F00 0x5\n";
    }
    said =
      Run("logman start thornswood-8428 -pf \"" + providers.string() +
          "\" -o \"" + file.string() + "\" -bs 1024 -nb 64 256 -ets 2>&1");
    running = fs::exists(file, ec);
  }

  // Ends the trace, and says in every run whether there was one, so a trace
  // that stopped working shows before the day it is needed.
  void End(bool keep)
  {
    if (!running) {
      if (!said.empty()) {
        std::cout << "      no trace of the crash, logman said: " << said
                  << "\n";
      }
      return;
    }
    running = false;
    Run("logman stop thornswood-8428 -ets 2>&1");
    std::error_code ec;
    auto size = fs::file_size(file, ec);
    std::cout << "      a trace of the crash, " << (ec ? 0 : size / 1024)
              << " KB, " << (keep ? "kept: " + file.string() : "not kept")
              << "\n";
    if (!keep) {
      fs::remove(file, ec);
    }
  }

private:
  fs::path file;
  std::string said;
  bool running = false;
};

// What Windows recorded about crashes in the last two minutes: the
// Application log's "Application Error" (1000) and "Windows Error Reporting"
// (1001) events, newest first, and whether the WER service is running.
// Printed after the crash after Allow (Thornswood #8428): on 7 Dec one run on
// a Windows runner left no dump with nothing to say why, so every run now
// says what Windows did with that crash.
void PrintWhatWindowsRecorded(DWORD pid)
{
  std::cout << "      what Windows recorded for the crash of process " << pid
            << ":\n";
  const char* commands[] = {
    "wevtutil qe Application /rd:true /c:10 /f:text "
    "\"/q:*[System[(Provider[@Name='Application Error'] or "
    "Provider[@Name='Windows Error Reporting']) and "
    "TimeCreated[timediff(@SystemTime) <= 120000]]]\" 2>&1",
    "sc query WerSvc 2>&1"
  };
  for (const char* command : commands) {
    std::cout << "      > " << command << "\n";
    FILE* out = _popen(command, "r");
    if (!out) {
      std::cout << "      (could not run it)\n";
      continue;
    }
    char buffer[512];
    while (fgets(buffer, sizeof(buffer), out)) {
      std::cout << "      " << buffer;
    }
    std::cout << "      (ended " << _pclose(out) << ")\n";
  }
}

// Runs this program again as `how`, with LocalDumps writing into `dir`, and
// says what it ended with, how many dumps it left and which process it was,
// when it ended, and what the folder held at the count.
void CrashOnce(const std::wstring& how, const fs::path& dir, DWORD& exitCode,
               int& dumps, DWORD& pid, ULONGLONG& endedTick, Listing& atCount,
               Processes& werAtCount)
{
  std::error_code ec;
  fs::remove_all(dir, ec);
  fs::create_directories(dir);

  HKEY key = nullptr;
  RegCreateKeyExW(HKEY_LOCAL_MACHINE, kLocalDumps, 0, nullptr, 0,
                  KEY_SET_VALUE, nullptr, &key, nullptr);
  std::wstring folder = dir.wstring();
  RegSetValueExW(key, L"DumpFolder", 0, REG_EXPAND_SZ,
                 reinterpret_cast<const BYTE*>(folder.c_str()),
                 static_cast<DWORD>((folder.size() + 1) * sizeof(wchar_t)));
  DWORD type = 1, count = 2;
  RegSetValueExW(key, L"DumpType", 0, REG_DWORD,
                 reinterpret_cast<const BYTE*>(&type), sizeof(type));
  RegSetValueExW(key, L"DumpCount", 0, REG_DWORD,
                 reinterpret_cast<const BYTE*>(&count), sizeof(count));
  RegCloseKey(key);

  wchar_t self[MAX_PATH];
  GetModuleFileNameW(nullptr, self, MAX_PATH);
  std::wstring line = L"\"" + std::wstring(self) + L"\" " + how;
  STARTUPINFOW si{ sizeof(si) };
  PROCESS_INFORMATION pi{};
  exitCode = 0;
  pid = 0;
  if (CreateProcessW(self, line.data(), nullptr, nullptr, FALSE, 0, nullptr,
                     nullptr, &si, &pi)) {
    pid = pi.dwProcessId;
    WaitForSingleObject(pi.hProcess, INFINITE);
    GetExitCodeProcess(pi.hProcess, &exitCode);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
  }
  endedTick = GetTickCount64();
  dumps = Dumps(dir);
  atCount = List(dir);
  werAtCount = WerProcesses();
}
#endif

}

int main(int argc, char** argv)
{
#ifdef _WIN32
  std::string arg = argc > 1 ? argv[1] : "";
  if (arg == "crash-as-node") {
    SetErrorMode(kLibuvErrorMode);
    Crash();
  }
  if (arg == "crash-as-addon") {
    SetErrorMode(kLibuvErrorMode);
    CrashReporting::Allow();
    Crash();
  }
  if (argc < 2) {
    std::cout << "usage: crash-reporting-test <scratch folder>\n";
    return 2;
  }

  // Allow itself, in this process.
  SetErrorMode(kLibuvErrorMode);
  std::string error = CrashReporting::Allow();
  Check(error.empty(),
        "Allow says nothing failed" +
          (error.empty() ? std::string() : ": " + error));
  UINT mode = GetErrorMode();
  Check(!(mode & SEM_NOGPFAULTERRORBOX),
        "after Allow, Windows Error Reporting is invoked for a crash "
        "(SEM_NOGPFAULTERRORBOX is clear)");
  Check((mode & SEM_FAILCRITICALERRORS) && (mode & SEM_NOOPENFILEERRORBOX),
        "the rest of libuv's error mode is kept (no dialog for a missing "
        "disk or file)");
  DWORD flags = 0;
  Check(SUCCEEDED(WerGetFlags(GetCurrentProcess(), &flags)) &&
          (flags & WER_FAULT_REPORTING_NO_UI),
        "and it reports with no dialog (WER_FAULT_REPORTING_NO_UI)");

  // A real crash both ways, with LocalDumps armed the way the box has it for
  // node.exe.
  HKEY key = nullptr;
  LSTATUS created =
    RegCreateKeyExW(HKEY_LOCAL_MACHINE, kLocalDumps, 0, nullptr, 0,
                    KEY_SET_VALUE, nullptr, &key, nullptr);
  if (created != ERROR_SUCCESS) {
    bool ci = GetEnvironmentVariableA("CI", nullptr, 0) > 0;
    std::cout << (ci ? "FAIL  " : "SKIP  ")
              << "the crashes: arming LocalDumps for this program needs "
                 "administrator (RegCreateKeyEx said "
              << created << ")\n";
    if (ci) {
      ++failed;
    }
  } else {
    RegCloseKey(key);
    fs::path root = fs::absolute(argv[1]);

    DWORD code = 0;
    int dumps = 0;
    DWORD pid = 0;
    ULONGLONG ended = 0;
    Listing atCount;
    Processes werAtCount;
    CrashOnce(L"crash-as-node", root / "as-node", code, dumps, pid, ended,
              atCount, werAtCount);
    Check(code == EXCEPTION_ACCESS_VIOLATION,
          "with libuv's error mode alone the crash ends the process with "
          "0xC0000005, as the dev server's task did (exit code " +
            std::to_string(code) + ")");
    Check(dumps == 0,
          "and leaves no dump although LocalDumps is armed, as on the box (" +
            std::to_string(dumps) + " dumps)");

    CrashTrace trace(root);
    CrashOnce(L"crash-as-addon", root / "as-addon", code, dumps, pid, ended,
              atCount, werAtCount);
    trace.End(dumps != 1);
    Check(code == EXCEPTION_ACCESS_VIOLATION,
          "after Allow the same crash ends it with 0xC0000005 (exit code " +
            std::to_string(code) + ")");
    Check(dumps == 1,
          "and Windows writes its dump (" + std::to_string(dumps) + " dumps)");
    // Every run, so a run that keeps its dump shows what Windows records
    // when it works, beside the run that misses one.
    PrintWhatWindowsRecorded(pid);
    FollowTheReport(pid, root / "as-addon", ended, atCount, werAtCount);

    RegDeleteKeyExW(HKEY_LOCAL_MACHINE, kLocalDumps, 0, 0);
  }

  std::cout << (failed ? "FAILED\n" : "ALL PASSED\n");
  return failed ? 1 : 0;
#else
  (void)argc;
  (void)argv;
  Check(CrashReporting::Allow().empty(),
        "Allow changes nothing where there is no Windows Error Reporting");
  std::cout << "SKIP  the crashes: Windows Error Reporting is Windows only\n";
  std::cout << (failed ? "FAILED\n" : "ALL PASSED\n");
  return failed ? 1 : 0;
#endif
}
