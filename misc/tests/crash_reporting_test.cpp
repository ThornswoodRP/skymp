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
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

#ifdef _WIN32
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  include <Windows.h>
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

// How long WER's 1001 events are looked for after the child ends. CMake
// passes it in and sets the test's time limit from it (unit/CMakeLists.txt),
// so the two cannot drift apart.
constexpr ULONGLONG kReportWindowMs = CRASH_REPORT_WINDOW_SECONDS * 1000ULL;

// Thornswood #8428, measuring only: the dump count and its check above are
// taken the moment the child ends, and on 14 Dec one run counted 0 with the
// crash in the Application log (event 1000, a Report Id) and WerSvc running.
// This says whether the dump turns up once WER finishes that report: it
// finds the Report Id in the child's event 1000, looks for the event 1001
// that names it until it is logged or the window ends, then lists the
// folder again, and prints both listings. Nothing here changes what the test
// checks.
void FollowTheReport(DWORD pid, const fs::path& dir, ULONGLONG endedTick,
                     const Listing& atCount)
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

  std::string report;
  ULONGLONG deadline = endedTick + kReportWindowMs;
  for (;;) {
    if (!reportId.empty()) {
      for (const auto& event : Events(
             Run("wevtutil qe Application /rd:true /c:20 /f:text "
                 "\"/q:*[System[Provider[@Name='Windows Error Reporting'] "
                 "and (EventID=1001) and TimeCreated[timediff(@SystemTime) "
                 "<= 300000]]]\" 2>&1"))) {
        if (Lower(event).find(Lower(reportId)) != std::string::npos) {
          report = event;
          break;
        }
      }
    }
    if (!report.empty() || GetTickCount64() >= deadline) {
      break;
    }
    Sleep(1000);
  }
  ULONGLONG waited = GetTickCount64() - endedTick;
  if (!report.empty()) {
    std::cout << "      event 1001 for that report was logged, found "
              << waited << " ms after the child ended:\n";
    std::istringstream lines(report);
    std::string line;
    while (std::getline(lines, line)) {
      std::cout << "        " << line << "\n";
    }
  } else {
    std::cout << "      no event 1001 for that report by the end of its "
              << kReportWindowMs / 1000 << " s window (" << waited
              << " ms after the child ended)\n";
  }

  Print(atCount, "when the test counted, straight after the child ended");
  Print(List(dir), report.empty() ? "again at the end of the window"
                                  : "again after event 1001");
}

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
               int& dumps, DWORD& pid, ULONGLONG& endedTick, Listing& atCount)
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
    CrashOnce(L"crash-as-node", root / "as-node", code, dumps, pid, ended,
              atCount);
    Check(code == EXCEPTION_ACCESS_VIOLATION,
          "with libuv's error mode alone the crash ends the process with "
          "0xC0000005, as the dev server's task did (exit code " +
            std::to_string(code) + ")");
    Check(dumps == 0,
          "and leaves no dump although LocalDumps is armed, as on the box (" +
            std::to_string(dumps) + " dumps)");

    CrashOnce(L"crash-as-addon", root / "as-addon", code, dumps, pid, ended,
              atCount);
    Check(code == EXCEPTION_ACCESS_VIOLATION,
          "after Allow the same crash ends it with 0xC0000005 (exit code " +
            std::to_string(code) + ")");
    Check(dumps == 1,
          "and Windows writes its dump (" + std::to_string(dumps) + " dumps)");
    // Every run, so a run that keeps its dump shows what Windows records
    // when it works, beside the run that misses one.
    PrintWhatWindowsRecorded(pid);
    FollowTheReport(pid, root / "as-addon", ended, atCount);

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
