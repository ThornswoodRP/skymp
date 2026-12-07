#pragma once
#include <cerrno>
#include <cstdint>
#include <fstream>
#include <functional>
#include <iterator>
#include <mutex>
#include <sstream>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

// Files read off the game's thread, for sp.readFileInBackground (Thornswood
// #8344).
//
// A plugin that reads a file with fs.readFileSync waits on the disk on the
// game's thread, and a busy disk holds the frame. fs.readFile answers through
// Node's libuv loop, but SkyrimPlatform runs that loop (JsEngine::Tick, with
// its microtask checkpoint) only at the start of an update, never on tick, so
// at the main menu, where only tick fires, its answer never comes. Running
// the loop on tick as well is not the way: promises SkyrimPlatform resolves
// in an update (Utility.wait and every other latent Papyrus call) would then
// continue on the tick before the next update, where every game call throws.
//
// So a read is asked here, done on a worker the caller supplies, and handed
// back by Take() on the thread that asks, which SkyrimPlatform does on every
// tick, at the menu and in the world alike. No game types and no Node types,
// so misc/tests/background_file_reads_test.cpp runs it on the real file
// system without the game.
class BackgroundFileReads
{
public:
  struct Result
  {
    uint64_t id = 0;
    bool ok = false;
    std::string text;  // the whole file, as bytes, when ok
    std::string error; // why not, when not ok
  };

  // Runs a task off the caller's thread: a thread pool in the game.
  using Runner = std::function<void(std::function<void()>)>;

  explicit BackgroundFileReads(Runner runner_)
    : runner(std::move(runner_))
  {
  }

  // Starts reading path and returns at once with the read's id. The path is
  // opened as given, relative to the working directory (the game's folder),
  // as fs opens it.
  uint64_t Ask(const std::string& path)
  {
    uint64_t id;
    {
      std::lock_guard l(m);
      id = ++lastId;
    }
    auto self = this;
    runner([self, id, path] {
      Result r = ReadWhole(path);
      r.id = id;
      std::lock_guard l(self->m);
      self->done.push_back(std::move(r));
    });
    return id;
  }

  // The reads finished since the last Take, in the order they finished.
  std::vector<Result> Take()
  {
    std::lock_guard l(m);
    std::vector<Result> out;
    out.swap(done);
    return out;
  }

  static Result ReadWhole(const std::string& path)
  {
    Result r;
    std::ifstream f(path, std::ios::binary);
    if (!f) {
      r.error = "could not open " + path + ": " +
        std::generic_category().message(errno);
      return r;
    }
    std::ostringstream ss;
    ss << f.rdbuf();
    if (f.bad()) {
      r.error = "could not read " + path;
      return r;
    }
    r.text = ss.str();
    r.ok = true;
    return r;
  }

private:
  const Runner runner;
  std::mutex m;
  uint64_t lastId = 0;
  std::vector<Result> done;
};
