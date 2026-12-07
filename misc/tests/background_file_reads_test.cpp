// The reads behind sp.readFileInBackground (Thornswood #8344), on the real
// file system: Ask returns before the file is read, the asking thread never
// reads, each read comes back once with the whole file or why it could not,
// and Take hands over only what has finished.
//
//     background-file-reads-test <scratch folder>
#include "BackgroundFileReads.h"
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <deque>
#include <filesystem>
#include <fstream>
#include <thread>

int failed = 0;
#define CHECK(x)                                                              \
  do {                                                                        \
    if (!(x)) {                                                               \
      ++failed;                                                               \
      std::printf("FAIL line %d: %s\n", __LINE__, #x);                        \
    }                                                                         \
  } while (0)

// A worker the test holds: nothing runs until Release, and then on its own
// thread, never on the one that asked.
struct HeldWorker
{
  std::mutex m;
  std::condition_variable cv;
  std::deque<std::function<void()>> tasks;
  bool released = false;
  bool stopping = false;
  std::thread::id ranOn;
  std::thread t;

  HeldWorker()
    : t([this] {
      for (;;) {
        std::function<void()> task;
        {
          std::unique_lock l(m);
          cv.wait(l,
                  [this] { return stopping || (released && !tasks.empty()); });
          if (tasks.empty()) {
            return;
          }
          task = std::move(tasks.front());
          tasks.pop_front();
        }
        ranOn = std::this_thread::get_id();
        task();
      }
    })
  {
  }
  ~HeldWorker()
  {
    {
      std::lock_guard l(m);
      stopping = true;
      released = true;
    }
    cv.notify_all();
    t.join();
  }
  void Push(std::function<void()> task)
  {
    {
      std::lock_guard l(m);
      tasks.push_back(std::move(task));
    }
    cv.notify_all();
  }
  void Release()
  {
    {
      std::lock_guard l(m);
      released = true;
    }
    cv.notify_all();
  }
  size_t Waiting()
  {
    std::lock_guard l(m);
    return tasks.size();
  }
};

static void Write(const std::filesystem::path& p, const std::string& text)
{
  std::ofstream f(p, std::ios::binary);
  f << text;
}

// Takes until n reads have come back, or two seconds pass.
static std::vector<BackgroundFileReads::Result> TakeAll(
  BackgroundFileReads& reads, size_t n)
{
  std::vector<BackgroundFileReads::Result> all;
  const auto until =
    std::chrono::steady_clock::now() + std::chrono::seconds(2);
  while (all.size() < n && std::chrono::steady_clock::now() < until) {
    for (auto& r : reads.Take()) {
      all.push_back(std::move(r));
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  return all;
}

int main(int argc, char** argv)
{
  if (argc < 2) {
    std::printf("usage: background-file-reads-test <scratch folder>\n");
    return 2;
  }
  const std::filesystem::path dir = argv[1];
  std::filesystem::remove_all(dir);
  std::filesystem::create_directories(dir);

  const std::string pass = "jp1.eyJwIjo3MDB9.mac\r\n";
  std::string big(3 * 1024 * 1024, 'x');
  big[0] = '\0'; // bytes, not a C string
  big[big.size() - 1] = 'z';
  Write(dir / "thornswood-pass.txt", pass);
  Write(dir / "big.bin", big);
  Write(dir / "empty.txt", "");

  {
    HeldWorker worker;
    BackgroundFileReads reads(
      [&worker](std::function<void()> task) { worker.Push(std::move(task)); });

    const auto idPass = reads.Ask((dir / "thornswood-pass.txt").string());
    const auto idBig = reads.Ask((dir / "big.bin").string());
    const auto idMissing = reads.Ask((dir / "not-there.txt").string());
    const auto idEmpty = reads.Ask((dir / "empty.txt").string());

    CHECK(idPass != idBig && idBig != idMissing && idMissing != idEmpty);
    CHECK(worker.Waiting() == 4);
    CHECK(reads.Take().empty()); // nothing read on the asking thread

    // The pass changes on disk before the worker gets to it: the read is
    // of the file as it is when it is read, not when it was asked.
    const std::string renewed = "jp1.eyJwIjo3MDB9.mac2";
    Write(dir / "thornswood-pass.txt", renewed);

    worker.Release();
    auto all = TakeAll(reads, 4);
    CHECK(all.size() == 4);
    CHECK(worker.ranOn != std::this_thread::get_id());

    int seen = 0;
    for (auto& r : all) {
      if (r.id == idPass) {
        ++seen;
        CHECK(r.ok && r.text == renewed && r.error.empty());
      } else if (r.id == idBig) {
        ++seen;
        CHECK(r.ok && r.text.size() == big.size() && r.text == big);
      } else if (r.id == idMissing) {
        ++seen;
        CHECK(!r.ok && r.text.empty());
        CHECK(r.error.find("not-there.txt") != std::string::npos);
      } else if (r.id == idEmpty) {
        ++seen;
        CHECK(r.ok && r.text.empty());
      }
    }
    CHECK(seen == 4);
    CHECK(reads.Take().empty()); // each comes back once
  }

  // On a real thread of its own, the way the game runs it: asked again and
  // again, every answer comes back.
  {
    std::vector<std::thread> threads;
    std::mutex tm;
    BackgroundFileReads reads([&](std::function<void()> task) {
      std::lock_guard l(tm);
      threads.emplace_back(std::move(task));
    });
    std::vector<uint64_t> ids;
    for (int i = 0; i < 50; ++i) {
      ids.push_back(reads.Ask((dir / "thornswood-pass.txt").string()));
    }
    auto all = TakeAll(reads, ids.size());
    {
      std::lock_guard l(tm);
      for (auto& t : threads) {
        t.join();
      }
    }
    CHECK(all.size() == ids.size());
    bool allOk = true;
    for (auto& r : all) {
      allOk = allOk && r.ok && r.text == "jp1.eyJwIjo3MDB9.mac2";
    }
    CHECK(allOk);
  }

  std::filesystem::remove_all(dir);
  if (failed) {
    std::printf("%d failed\n", failed);
    return 1;
  }
  std::printf("background file reads: all passed\n");
  return 0;
}
