#include "ProcessEndHook.h"

#include <Windows.h>
#include <atomic>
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
  auto exitProcess =
    reinterpret_cast<TExitProcess>(GetProcAddress(kernel32, "ExitProcess"));
  auto terminateProcess = reinterpret_cast<TTerminateProcess>(
    GetProcAddress(kernel32, "TerminateProcess"));
  g_shutdownInProgress = reinterpret_cast<TRtlDllShutdownInProgress>(
    GetProcAddress(ntdll, "RtlDllShutdownInProgress"));
  if (!exitProcess || !terminateProcess || !g_shutdownInProgress) {
    g_why = "ExitProcess, TerminateProcess or RtlDllShutdownInProgress is "
            "not exported";
    return false;
  }

  g_onEnd = onEnd;
  // Mhook_SetHook puts the address of the original's trampoline where the
  // pointer it is given points, so the hooks call through these.
  g_exitProcess = exitProcess;
  g_terminateProcess = terminateProcess;
  if (!Mhook_SetHook(reinterpret_cast<PVOID*>(&g_exitProcess),
                     reinterpret_cast<PVOID>(HookedExitProcess))) {
    g_why = "mhook could not hook ExitProcess";
    g_exitProcess = nullptr;
    g_terminateProcess = nullptr;
    return false;
  }
  if (!Mhook_SetHook(reinterpret_cast<PVOID*>(&g_terminateProcess),
                     reinterpret_cast<PVOID>(HookedTerminateProcess))) {
    g_why = "mhook could not hook TerminateProcess";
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
