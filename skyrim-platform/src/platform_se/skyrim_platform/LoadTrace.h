#pragma once
// TEMPORARY Thornswood #7763, #8888: where the game's start goes

/*
  THORNSWOOD PATCH (#6200): where the game's start goes, measured, from the
  plugin's load to the game's data load and on to the plugins' first tick
  (#7763). On 26 Nov 2026 the page drew at 16:13:34.9 and the data load came
  at 16:13:43.96, and no cursor can come up before it, so the first screen
  sat nine seconds with no cursor. A second thread looks at the game's main
  thread every 10 ms: which module it is in, which plugin file the game is
  reading, and the time, processor and disk each step between SKSE messages
  took. The 27 Nov start showed the main thread 70% in win32u.dll and almost
  never in SkyrimSE.exe for the 18.5 s from input loaded to the data load,
  while the game used 2.6 processors, so the load runs on other threads: each
  second it also finds the game's busiest other threads, by processor, names
  them (their description and the module they were started in) and looks at
  those the same way until the next second. At the plugins' first tick it
  writes the totals as "[load]" lines and stops. That tick is the first task
  the game's main thread runs for the plugins after the data load: on starts
  of 28 and 29 Nov it came up to 3.2 s after the data load, with the
  character choice on screen and reading no mouse (Thornswood #7763), so the
  time after the data load is its own step, "after data loaded". Every line
  goes to skyrim-platform.log and to Data\Platform\thornswood-load.log, which
  holds the start alone: the launcher sends only the tail of
  skyrim-platform.log when a session ends, so this small file is how every
  Dev session brings its start. When the main thread used no processor over a
  whole second, it also writes the frames that thread waits in, as module and
  offset, or notes once when that stack was unavailable (Thornswood #8888:
  on 13 Dec the main thread waited before the data load until the game
  closed). It changes nothing in the game and will be taken out once its
  cause is fixed.
*/
namespace LoadTrace {
// On the game's main thread, in SKSEPlugin_Load.
void Start();

// Keep the furniture protection results with this session's startup trace:
// ending an interaction (#6884) and clearing an actor's sets (#8722).
void MarkFurnitureProtection(bool endInteraction, bool clearSets);

// Each SKSE message, as the game's main thread passes it to plugins, up to
// the data load's.
void Mark(uint32_t skseMessageType);

// The plugins' first tick, on the game's main thread, from the task the
// data load queues (TickHandler). It stops the thread sampler.
void FirstTick();

// The first task holds the input thread until its JavaScript work returns.
// Only fixed labels and elapsed time go in the small startup log.
void StartupStep(const char* step);
void FirstTickDone();
}
// END TEMPORARY Thornswood #7763, #8888
