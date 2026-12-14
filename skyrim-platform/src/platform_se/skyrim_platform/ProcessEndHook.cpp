#include "ProcessEndHook.h"

#include <Windows.h>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <mhook-lib/mhook.h>

// Thornswood #8957. Why: ProcessEndHook.h.
namespace {
using TExitProcess = VOID(WINAPI*)(UINT);
using TTerminateProcess = BOOL(WINAPI*)(HANDLE, UINT);
using TRtlDllShutdownInProgress = BOOLEAN(NTAPI*)();

TExitProcess g_exitProcess = nullptr;
TTerminateProcess g_terminateProcess = nullptr;
TRtlDllShutdownInProgress g_shutdownInProgress = nullptr;
void (*g_onEnd)(const char*) = nullptr;
std::atomic_bool g_ran{ false };
std::atomic_bool g_installed{ false };
const char* g_why = "";
char g_whyText[256] = {};

// g_why for a hook mhook refused: which function, where it was, and its first
// bytes, so the next reader of a log or a test sees what mhook was given.
void RefusedAt(const char* name, void* at)
{
  HMODULE module = nullptr;
  char path[MAX_PATH] = {};
  GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                       GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                     static_cast<LPCSTR>(at), &module);
  if (module) {
    GetModuleFileNameA(module, path, MAX_PATH);
  }
  const char* file = strrchr(path, '\\');
  file = file ? file + 1 : path;
  const auto* b = static_cast<const unsigned char*>(at);
  snprintf(
    g_whyText, sizeof(g_whyText),
    "mhook could not hook %s at %s+0x%llx, which begins "
    "%02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x",
    name, file,
    static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(at) -
                                    reinterpret_cast<uintptr_t>(module)),
    b[0], b[1], b[2], b[3], b[4], b[5], b[6], b[7], b[8], b[9], b[10], b[11]);
  g_why = g_whyText;
}

// The code an export runs. mhook refused kernel32's ExitProcess itself on
// the build machine's Windows (job 151292415247). kernel32's exports can be
// a single jump to where the work is (kernelbase.dll, ntdll.dll): an
// indirect jmp [rip+disp32], with a REX.W prefix (48 FF 25) or without
// (FF 25), or a jmp rel32 (E9). The hook goes where the jumps lead, and a
// refusal names the bytes it was given (RefusedAt).
void* FollowJumps(void* function)
{
  auto* p = static_cast<unsigned char*>(function);
  for (int i = 0; i < 4 && p; ++i) {
    int32_t disp = 0;
    if (p[0] == 0x48 && p[1] == 0xFF && p[2] == 0x25) {
      memcpy(&disp, p + 3, sizeof(disp));
      memcpy(&p, p + 7 + disp, sizeof(p));
    } else if (p[0] == 0xFF && p[1] == 0x25) {
      memcpy(&disp, p + 2, sizeof(disp));
      memcpy(&p, p + 6 + disp, sizeof(p));
    } else if (p[0] == 0xE9) {
      memcpy(&disp, p + 1, sizeof(disp));
      p = p + 5 + disp;
    } else {
      break;
    }
  }
  return p;
}

bool IsThisProcess(HANDLE process)
{
  return process == GetCurrentProcess() ||
    (process && GetProcessId(process) == GetCurrentProcessId());
}

void EndOnce(const char* how)
{
  // Windows has begun shutting the process down (ExitProcess past its entry,
  // in DLL detach): the other threads are gone, so nothing that waits on them
  // may run now.
  if (g_shutdownInProgress && g_shutdownInProgress()) {
    return;
  }
  if (g_ran.exchange(true)) {
    return;
  }
  if (g_onEnd) {
    g_onEnd(how);
  }
}

VOID WINAPI HookedExitProcess(UINT exitCode)
{
  EndOnce("ExitProcess");
  g_exitProcess(exitCode);
}

BOOL WINAPI HookedTerminateProcess(HANDLE process, UINT exitCode)
{
  if (IsThisProcess(process)) {
    EndOnce("TerminateProcess");
  }
  return g_terminateProcess(process, exitCode);
}
}

bool ProcessEndHook::Install(void (*onEnd)(const char* how))
{
  if (g_installed.load()) {
    return true;
  }
  const HMODULE kernel32 = GetModuleHandleW(L"kernel32.dll");
  const HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
  if (!kernel32 || !ntdll) {
    g_why = "kernel32.dll or ntdll.dll is not loaded";
    return false;
  }
  /*
    ExitProcess is hooked where it does its work, ntdll's RtlExitUserProcess.
    kernel32's ExitProcess on the build machine's Windows begins
    48 83 EC 28 48 FF 15 ..: sub rsp, 28h, then a call through a pointer
    beside itself (job 151295673165), which mhook would not move, and that
    call is to RtlExitUserProcess. Every way a process ends itself on its own
    thread comes through it: ExitProcess, and the C runtime's exit after it.
  */
  auto exitProcess = reinterpret_cast<TExitProcess>(
    GetProcAddress(ntdll, "RtlExitUserProcess"));
  auto terminateProcess = reinterpret_cast<TTerminateProcess>(
    GetProcAddress(kernel32, "TerminateProcess"));
  g_shutdownInProgress = reinterpret_cast<TRtlDllShutdownInProgress>(
    GetProcAddress(ntdll, "RtlDllShutdownInProgress"));
  if (!exitProcess || !terminateProcess || !g_shutdownInProgress) {
    g_why = "RtlExitUserProcess, TerminateProcess or "
            "RtlDllShutdownInProgress is not exported";
    return false;
  }

  g_onEnd = onEnd;
  // Mhook_SetHook puts the address of the original's trampoline where the
  // pointer it is given points, so the hooks call through these.
  g_exitProcess = reinterpret_cast<TExitProcess>(
    FollowJumps(reinterpret_cast<void*>(exitProcess)));
  g_terminateProcess = reinterpret_cast<TTerminateProcess>(
    FollowJumps(reinterpret_cast<void*>(terminateProcess)));
  if (!g_exitProcess || !g_terminateProcess) {
    g_why = "a jump from ExitProcess or TerminateProcess leads nowhere";
    g_exitProcess = nullptr;
    g_terminateProcess = nullptr;
    return false;
  }
  if (!Mhook_SetHook(reinterpret_cast<PVOID*>(&g_exitProcess),
                     reinterpret_cast<PVOID>(HookedExitProcess))) {
    RefusedAt("RtlExitUserProcess", reinterpret_cast<void*>(g_exitProcess));
    g_exitProcess = nullptr;
    g_terminateProcess = nullptr;
    return false;
  }
  if (!Mhook_SetHook(reinterpret_cast<PVOID*>(&g_terminateProcess),
                     reinterpret_cast<PVOID>(HookedTerminateProcess))) {
    RefusedAt("TerminateProcess", reinterpret_cast<void*>(g_terminateProcess));
    Mhook_Unhook(reinterpret_cast<PVOID*>(&g_exitProcess));
    g_exitProcess = nullptr;
    g_terminateProcess = nullptr;
    return false;
  }
  g_installed = true;
  return true;
}

const char* ProcessEndHook::Why()
{
  return g_why;
}

bool ProcessEndHook::Ran()
{
  return g_ran.load();
}
