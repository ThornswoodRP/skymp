import * as fs from "fs";
import * as path from "path";

// THORNSWOOD (Thornswood #9056). A stop that waits for the saves.
//
// The world keeps its changes in memory and writes them in batches behind the
// tick (WorldState::TickSaveStorage). Until this, nothing ever stopped the
// server any other way than ending its process: the box's scripts and its
// deploy agent stop the scheduled task, which ends node at once, so whatever
// was queued or half written at that moment was lost (a MongoDB batch is one
// ordered bulk write with no transaction, so a batch cut in two keeps its
// first half). WorldState::CompleteSavesForShutdown, which drains every
// accepted save, was there and nothing called it.
//
// Now the process is asked to stop: the file stop.json in the data folder,
// naming this process by its id ({"pid": 1234}), or SIGINT or SIGTERM (Ctrl+C
// in a console). Between two ticks, so nothing of the world is half done, the
// file is taken away, no more ticks or gamemode work run, every accepted save
// is written, and the process ends: 0 once the writes are done, 1 when they
// could not be (the line says why). A stop.json naming another process is
// one an earlier process never read; it is said once and stops nothing.

export const kStopFileName = "stop.json";

// What CompleteSavesForShutdown is given. Its own limit is 30 seconds; the box
// waits longer than this for the process to end (Swap.ps1, the deploy agent).
export const kSaveTimeoutMs = 25000;

export interface StopTarget {
  completeSavesForShutdown(timeoutMs: number): {
    readonly phase: string;
    readonly supportsDurableUpsert: boolean;
  };
}

export interface StopHooks {
  log: (...args: unknown[]) => void;
  error: (...args: unknown[]) => void;
  exit: (code: number) => void;
}

export class ServerStop {
  private stopping = false;
  private saidLeftover = "";

  constructor(
    private readonly file: string,
    private readonly ownPid: number,
    private readonly hooks: StopHooks
  ) {}

  static inDataDir(dataDir: string, ownPid: number, hooks: StopHooks) {
    return new ServerStop(path.resolve(dataDir, kStopFileName), ownPid, hooks);
  }

  get isStopping(): boolean {
    return this.stopping;
  }

  // Whether stop.json asks this process to stop. A file that is not there,
  // names another process or cannot be read asks nothing; the last two are
  // said once per file.
  askedByFile(): boolean {
    let raw: string;
    try {
      raw = fs.readFileSync(this.file, "utf8");
    } catch (e) {
      if ((e as NodeJS.ErrnoException).code === "ENOENT") {
        this.saidLeftover = "";
        return false;
      }
      this.sayOnce(`could not be read (${(e as Error).message})`);
      return false;
    }
    let pid: unknown;
    try {
      pid = (JSON.parse(raw) as { pid?: unknown } | null)?.pid;
    } catch (e) {
      this.sayOnce(`is not JSON (${(e as Error).message})`);
      return false;
    }
    if (pid !== this.ownPid) {
      this.sayOnce(`names process ${JSON.stringify(pid)}, not this one (${this.ownPid}), so it stops nothing`);
      return false;
    }
    return true;
  }

  // Ends the process once every accepted save is written. Called between two
  // ticks; never returns to the caller's loop (hooks.exit ends the process).
  stop(server: StopTarget, why: string): void {
    if (this.stopping) {
      return;
    }
    this.stopping = true;
    this.hooks.log(`[thornswood] stopping (${why}): no more ticks, writing every save first`);
    try {
      fs.rmSync(this.file, { force: true });
    } catch (e) {
      this.hooks.error(`[thornswood] stop: ${this.file} could not be removed (${(e as Error).message}); it names this process only, so no later one stops on it`);
    }
    const started = Date.now();
    try {
      const result = server.completeSavesForShutdown(kSaveTimeoutMs);
      this.hooks.log(`[thornswood] stop: every save written in ${Date.now() - started} ms (${result.phase}, durable ${result.supportsDurableUpsert}); the process ends`);
    } catch (e) {
      this.hooks.error(`[thornswood] stop: the saves could not all be written after ${Date.now() - started} ms: ${(e as Error).message}; the process ends`);
      this.hooks.exit(1);
      return;
    }
    this.hooks.exit(0);
  }

  private sayOnce(what: string): void {
    if (this.saidLeftover === what) {
      return;
    }
    this.saidLeftover = what;
    this.hooks.error(`[thornswood] stop: ${this.file} ${what}`);
  }
}
