#pragma once

// THORNSWOOD (Thornswood #8957). Runs a callback once as the game's process
// ends, on the thread that ends it, while every other thread still runs.
//
// Fork #247 (Thornswood #7686) said goodbye to the game server in
// SkyrimPlatformApp::EndMain, which Entry.cpp's ScopedCaller runs when the
// game's WinMain returns. On 13 Dec 2026, on main, no game session logged
// EndMain's "game end:" line, and the server timed out every game that was
// quit from Skyrim itself (eight of eight after 1:50 PM, 53 to 58 s after
// each close); only the front's own Close, which closes the connection
// before win32.exitProcess, was said goodbye to. So the game ends its process
// without its WinMain returning, and EndMain is never reached.
//
// Every way a process ends itself goes through kernel32's ExitProcess or
// TerminateProcess on its own handle: the C runtime's exit and _exit call
// ExitProcess, so a WinMain that returns is covered too. Both are hooked:
// ExitProcess where it does its work, ntdll's RtlExitUserProcess, and
// TerminateProcess where kernel32's export jumps to (ProcessEndHook.cpp).
//
// ExitProcess stops every other thread before it tells the DLLs, and RakNet's
// threads are among them, so a goodbye from DLL detach would wait on threads
// that are gone (the hang MpClientPlugin.dll's main.cpp avoids). The callback
// therefore runs at the entry of either function, never once Windows has
// begun shutting the process down: SkyrimPlatform's own Detach ends the
// process again with TerminateProcess from DLL detach (FlowManager), and that
// call passes the callback by.
//
// A process ended from outside (Task Manager) or by a crash runs nothing of
// its own, so those still leave the server to time the game out.
namespace ProcessEndHook {
// `how` names the function the process was ending through: "ExitProcess" or
// "TerminateProcess". Returns false, having hooked nothing, if either hook
// could not be set; true once both are in. Call it once.
bool Install(void (*onEnd)(const char* how));

// Whether onEnd ran. For the log and the test.
bool Ran();

// Why the last Install returned false, for the log and the test.
const char* Why();
}
