// CrashReporting::Allow, which scam_native.node calls as node loads it
// (Thornswood #1267), against Windows itself: a process that crashes with
// the error mode node's libuv gives every node process leaves no dump even
// with LocalDumps armed for it, which is the box on 21 October, and for the
// same crash after Allow Windows writes one.
//
// The check is that Windows starts the dump, seen by watching the folder,
// not that the file is there at the end (Thornswood #8428). Starting it is
// what Allow and the LocalDumps key decide; the rest is Windows' own, and
// Windows Server 2022 loses about one dump in seven where the processor has
// AMX (0x60000 in GetEnabledXStateFeatures), whatever the program. There a
// thread's registers take 11,567 bytes. WerFault.exe holds the crashed
// thread's in a smaller buffer near the top of its stack, and dbgcore.dll
// writes 11,567 bytes from there. Where the stack begins is random, so now
// and then it ends sooner; that write fails with 0xC00000E8 and WerFault
// deletes the dump. Measured 28 Dec 2026 on three GitHub runners with AMX:
// of 300 dumps, the 46 with less than 11,567 bytes of stack left were lost
// and the other 254 were kept.
//
//   crash-reporting-test <scratch folder>
//
// The crashes are this program run again with crash-as-node or
// crash-as-addon. Arming LocalDumps writes HKLM, which needs administrator:
// on GitHub's runners (CI set) it must work, elsewhere the crashes are
// skipped, saying so. The key it writes is this program's own and is removed
// afterwards.
#include "CrashReporting.h"

#include <cstdlib>
#include <filesystem>
#include <iostream>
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

// Every file made in a folder while this watches it, by name, whether or not
// it is still there afterwards.
class NewFiles
{
public:
  explicit NewFiles(const fs::path& dir)
  {
    folder =
      CreateFileW(dir.c_str(), FILE_LIST_DIRECTORY,
                  FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                  nullptr, OPEN_EXISTING,
                  FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OVERLAPPED, nullptr);
    pending.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    Ask();
  }

  ~NewFiles()
  {
    if (asked) {
      DWORD got = 0;
      CancelIoEx(folder, &pending);
      GetOverlappedResult(folder, &pending, &got, TRUE);
    }
    CloseHandle(pending.hEvent);
    if (folder != INVALID_HANDLE_VALUE) {
      CloseHandle(folder);
    }
  }

  // The names so far. The file system hands a change over as it happens, so
  // what a process that has ended made is here.
  std::vector<std::wstring> Names()
  {
    DWORD got = 0;
    while (asked && GetOverlappedResult(folder, &pending, &got, FALSE)) {
      asked = false;
      if (got == 0) {
        std::cout << "      more changes than the watch holds\n";
        break;
      }
      const auto* bytes = reinterpret_cast<const unsigned char*>(changes);
      for (DWORD at = 0;;) {
        const auto* change =
          reinterpret_cast<const FILE_NOTIFY_INFORMATION*>(bytes + at);
        if (change->Action == FILE_ACTION_ADDED) {
          names.emplace_back(change->FileName,
                             change->FileNameLength / sizeof(wchar_t));
        }
        if (change->NextEntryOffset == 0) {
          break;
        }
        at += change->NextEntryOffset;
      }
      Ask();
    }
    return names;
  }

  bool Watching() const { return asked; }

private:
  void Ask()
  {
    ResetEvent(pending.hEvent);
    asked = ReadDirectoryChangesW(folder, changes, sizeof(changes), FALSE,
                                  FILE_NOTIFY_CHANGE_FILE_NAME, nullptr,
                                  &pending, nullptr) != 0;
  }

  HANDLE folder = INVALID_HANDLE_VALUE;
  OVERLAPPED pending{};
  bool asked = false;
  DWORD changes[4096]{};
  std::vector<std::wstring> names;
};

struct Crashed
{
  DWORD exitCode = 0;
  bool watched = false;
  int started = 0; // dumps Windows began for the process
  int kept = 0;    // of those, the ones still there once it had ended
};

// Runs this program again as `how`, with LocalDumps writing into `dir`.
Crashed CrashOnce(const std::wstring& how, const fs::path& dir)
{
  Crashed crashed;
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

  NewFiles files(dir);
  crashed.watched = files.Watching();

  wchar_t self[MAX_PATH];
  GetModuleFileNameW(nullptr, self, MAX_PATH);
  std::wstring line = L"\"" + std::wstring(self) + L"\" " + how;
  STARTUPINFOW si{ sizeof(si) };
  PROCESS_INFORMATION pi{};
  if (CreateProcessW(self, line.data(), nullptr, nullptr, FALSE, 0, nullptr,
                     nullptr, &si, &pi)) {
    WaitForSingleObject(pi.hProcess, INFINITE);
    GetExitCodeProcess(pi.hProcess, &crashed.exitCode);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    std::wstring end = L"." + std::to_wstring(pi.dwProcessId) + L".dmp";
    for (const auto& name : files.Names()) {
      if (name.size() > end.size() &&
          name.compare(name.size() - end.size(), end.size(), end) == 0) {
        ++crashed.started;
        crashed.kept += fs::exists(dir / name, ec) ? 1 : 0;
      }
    }
  }
  return crashed;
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

    Crashed asNode = CrashOnce(L"crash-as-node", root / "as-node");
    Check(asNode.watched, "the first crash's dump folder is watched");
    Check(asNode.exitCode == EXCEPTION_ACCESS_VIOLATION,
          "with libuv's error mode alone the crash ends the process with "
          "0xC0000005, as the dev server's task did (exit code " +
            std::to_string(asNode.exitCode) + ")");
    Check(asNode.started == 0,
          "and Windows starts no dump although LocalDumps is armed, as on "
          "the box (" +
            std::to_string(asNode.started) + " started)");

    Crashed asAddon = CrashOnce(L"crash-as-addon", root / "as-addon");
    Check(asAddon.watched, "the second crash's dump folder is watched");
    Check(asAddon.exitCode == EXCEPTION_ACCESS_VIOLATION,
          "after Allow the same crash ends it with 0xC0000005 (exit code " +
            std::to_string(asAddon.exitCode) + ")");
    Check(asAddon.started == 1,
          "and Windows starts its dump in the LocalDumps folder (" +
            std::to_string(asAddon.started) + " started)");
    std::cout << "      " << asAddon.kept
              << " of them kept (the header says why Windows may drop it); "
                 "this machine's processor features: 0x"
              << std::hex << GetEnabledXStateFeatures() << std::dec << "\n";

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
