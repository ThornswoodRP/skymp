// ProcessEndHook (Thornswood #8957): the game server's goodbye runs once as
// the game's process ends, however it ends itself, on Windows itself.
//
//   process-end-hook-test <scratch folder>
//
// Each case is this program run again as a child that installs the real hook
// and then ends itself one way. The callback writes what it was called with
// into a file of the child's own; the parent reads the file and the child's
// exit code. The child's other thread stands for RakNet's: the callback asks
// it to answer and waits for the answer, which only works while that thread
// still runs, so a callback that came after Windows stopped the other threads
// would never finish and the case would time out.
//
// Cases:
//   exit       ExitProcess(3)                          -> "ExitProcess", 3
//   terminate  TerminateProcess(GetCurrentProcess(), 4) -> "TerminateProcess",
//   4 own-handle TerminateProcess(a real handle to itself) ->
//   "TerminateProcess", 5 crt-exit   std::exit(6), as a WinMain that returns
//   -> "ExitProcess", 6 other      TerminateProcess on another process, then
//   ExitProcess(7)
//                                                       -> "ExitProcess" once,
//                                                       7
//   detach     ExitProcess(8), then TerminateProcess(self) from a DLL
//              detach stand-in (a thread_local destructor, which runs
//              during ExitProcess's shutdown)           -> once, no hang
#include "../../skyrim-platform/src/platform_se/skyrim_platform/ProcessEndHook.h"

#include <cstdio>
#include <cstdlib>
#include <cwchar>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <sstream>
#include <string>

#ifndef NOMINMAX
#  define NOMINMAX
#endif
#include <Windows.h>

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

// ----------------------------------------------------------------- child --

// A plain array, not a std::wstring: std::exit destroys this program's
// statics before it calls ExitProcess, so a string here would be gone by the
// time the goodbye writes its line (the crt-exit case, job 151299671633).
wchar_t g_out[MAX_PATH * 4] = {};
HANDLE g_ask = nullptr;
HANDLE g_answer = nullptr;

void Append(const std::string& line)
{
  HANDLE f = CreateFileW(g_out, FILE_APPEND_DATA, FILE_SHARE_READ, nullptr,
                         OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (f == INVALID_HANDLE_VALUE) {
    return;
  }
  DWORD written = 0;
  const std::string text = line + "\n";
  WriteFile(f, text.data(), static_cast<DWORD>(text.size()), &written,
            nullptr);
  CloseHandle(f);
}

DWORD WINAPI Answerer(LPVOID)
{
  while (WaitForSingleObject(g_ask, INFINITE) == WAIT_OBJECT_0) {
    SetEvent(g_answer);
  }
  return 0;
}

void OnEnd(const char* how)
{
  // Like RakPeer::Shutdown: needs another thread of this process to answer.
  SetEvent(g_ask);
  const bool answered = WaitForSingleObject(g_answer, 5000) == WAIT_OBJECT_0;
  Append(std::string(how) + (answered ? " answered" : " unanswered"));
}

struct EndsAtDetach
{
  ~EndsAtDetach()
  {
    // Runs during ExitProcess's own shutdown (the loader calls this
    // program's TLS callbacks with DLL_PROCESS_DETACH, which run its
    // thread_local destructors), as FlowManager::CloseProcess runs from
    // SkyrimPlatform's DLL detach.
    Append("shutdown reached");
    TerminateProcess(GetCurrentProcess(), 9);
  }
};
thread_local EndsAtDetach* g_detach = nullptr;

int Child(const std::string& mode, const fs::path& out, const fs::path& self)
{
  wcsncpy_s(g_out, out.wstring().c_str(), _TRUNCATE);
  g_ask = CreateEventW(nullptr, FALSE, FALSE, nullptr);
  g_answer = CreateEventW(nullptr, FALSE, FALSE, nullptr);
  CreateThread(nullptr, 0, Answerer, nullptr, 0, nullptr);

  if (!ProcessEndHook::Install(&OnEnd)) {
    Append(std::string("not installed: ") + ProcessEndHook::Why());
    return 50;
  }
  Append("installed");

  if (mode == "exit") {
    ExitProcess(3);
  }
  if (mode == "terminate") {
    TerminateProcess(GetCurrentProcess(), 4);
  }
  if (mode == "own-handle") {
    HANDLE h =
      OpenProcess(PROCESS_TERMINATE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE,
                  GetCurrentProcessId());
    TerminateProcess(h, 5);
  }
  if (mode == "crt-exit") {
    std::exit(6);
  }
  if (mode == "other") {
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    std::wstring cmd = L"\"" + self.wstring() + L"\" sleep";
    if (CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, 0,
                       nullptr, nullptr, &si, &pi)) {
      TerminateProcess(pi.hProcess, 1);
      WaitForSingleObject(pi.hProcess, 10000);
      CloseHandle(pi.hThread);
      CloseHandle(pi.hProcess);
      Append("ended another process");
    }
    ExitProcess(7);
  }
  if (mode == "detach") {
    static thread_local EndsAtDetach detach;
    g_detach = &detach;
    ExitProcess(8);
  }
  return 60;
}

// ---------------------------------------------------------------- parent --

struct Run
{
  DWORD code = 0;
  bool finished = false;
  std::string out;
};

Run RunChild(const fs::path& self, const std::string& mode,
             const fs::path& dir)
{
  Run r;
  const fs::path out = dir / (mode + ".txt");
  std::error_code ec;
  fs::remove(out, ec);
  std::wstring cmd = L"\"" + self.wstring() + L"\" child " +
    std::wstring(mode.begin(), mode.end()) + L" \"" + out.wstring() + L"\"";
  STARTUPINFOW si{};
  si.cb = sizeof(si);
  PROCESS_INFORMATION pi{};
  if (!CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, 0, nullptr,
                      nullptr, &si, &pi)) {
    return r;
  }
  r.finished = WaitForSingleObject(pi.hProcess, 30000) == WAIT_OBJECT_0;
  if (!r.finished) {
    TerminateProcess(pi.hProcess, 99);
    WaitForSingleObject(pi.hProcess, 5000);
  }
  GetExitCodeProcess(pi.hProcess, &r.code);
  CloseHandle(pi.hThread);
  CloseHandle(pi.hProcess);
  std::ifstream f(out);
  std::stringstream ss;
  ss << f.rdbuf();
  r.out = ss.str();
  return r;
}

std::string Expect(const std::string& how)
{
  return "installed\n" + how + " answered\n";
}

}

int main(int argc, char* argv[])
{
  wchar_t selfBuf[MAX_PATH * 4] = {};
  GetModuleFileNameW(nullptr, selfBuf, static_cast<DWORD>(std::size(selfBuf)));
  const fs::path self = selfBuf;

  if (argc >= 2 && std::string(argv[1]) == "sleep") {
    Sleep(60000);
    return 0;
  }
  if (argc >= 4 && std::string(argv[1]) == "child") {
    return Child(argv[2], argv[3], self);
  }
  if (argc < 2) {
    std::cout << "usage: process-end-hook-test <scratch folder>\n";
    return 2;
  }
  const fs::path dir = argv[1];
  fs::create_directories(dir);

  {
    const Run r = RunChild(self, "exit", dir);
    Check(r.finished, "exit: the child ended");
    Check(r.code == 3,
          "exit: with the code it gave ExitProcess (" +
            std::to_string(r.code) + "; the child wrote: " + r.out + ")");
    Check(r.out == Expect("ExitProcess"),
          "exit: the goodbye ran once, at ExitProcess, while another thread "
          "still answered");
  }
  {
    const Run r = RunChild(self, "terminate", dir);
    Check(r.finished && r.code == 4,
          "terminate: ended with the code it gave TerminateProcess (" +
            std::to_string(r.code) + ")");
    Check(r.out == Expect("TerminateProcess"),
          "terminate: the goodbye ran once, at TerminateProcess on itself");
  }
  {
    const Run r = RunChild(self, "own-handle", dir);
    Check(r.finished && r.code == 5,
          "own-handle: ended with its code (" + std::to_string(r.code) + ")");
    Check(r.out == Expect("TerminateProcess"),
          "own-handle: a real handle to itself counts as itself");
  }
  {
    const Run r = RunChild(self, "crt-exit", dir);
    Check(r.finished && r.code == 6,
          "crt-exit: ended with its code (" + std::to_string(r.code) + ")");
    Check(r.out == Expect("ExitProcess"),
          "crt-exit: the C runtime's exit, as a WinMain that returns, is "
          "covered (the child wrote: " +
            r.out + ")");
  }
  {
    const Run r = RunChild(self, "other", dir);
    Check(r.finished && r.code == 7,
          "other: ended with its code (" + std::to_string(r.code) + ")");
    Check(r.out == "installed\nended another process\nExitProcess answered\n",
          "other: ending another process is not this one ending");
  }
  {
    const Run r = RunChild(self, "detach", dir);
    Check(r.finished,
          "detach: a TerminateProcess during shutdown does not "
          "hang the process");
    Check(r.out.find("shutdown reached") != std::string::npos,
          "detach: the TerminateProcess from shutdown was called");
    Check(r.out == Expect("ExitProcess") + "shutdown reached\n",
          "detach: the goodbye ran once, at ExitProcess, and not again "
          "from shutdown");
  }

  std::cout << "\n"
            << (failed ? "FAILED " : "passed ") << failed << " failure(s)\n";
  return failed ? 1 : 0;
}
