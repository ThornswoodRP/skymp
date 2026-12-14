// What a game hook does on the thread the game sent the event on (Thornswood
// #9057): hook scripts run right there in QuickJS and may change or blank the
// event, handlers are only matched and handed back for the script thread, and
// nothing waits for another thread. HookCore, QuickJSHookEngine, HookFilter
// and HooksStorage are the same files the game's SkyrimPlatform is built from.
//
//     hook-scripts-test
#include "skyrim_platform/HookCore.h"
#include "skyrim_platform/HooksStorage.h"
#include <atomic>
#include <chrono>
#include <cstdio>
#include <string>
#include <thread>
#include <vector>

int failed = 0;
int passed = 0;
#define CHECK(x)                                                              \
  do {                                                                        \
    if (!(x)) {                                                               \
      ++failed;                                                               \
      std::printf("FAIL line %d: %s\n", __LINE__, #x);                        \
    } else {                                                                  \
      ++passed;                                                               \
    }                                                                         \
  } while (0)

namespace {
std::vector<std::string> errors;

HookCore NewAnimationHook()
{
  return HookCore("sendAnimationEvent", "animEventName", "animationSucceeded",
                  [](const std::string& e) { errors.push_back(e); });
}

HookFilter For(std::optional<double> minId, std::optional<double> maxId,
               std::optional<std::string> pattern = std::nullopt)
{
  HookFilter f;
  f.minSelfId = minId;
  f.maxSelfId = maxId;
  if (pattern) {
    f.pattern = HookPattern::Parse(*pattern);
  }
  return f;
}

// One whole event, as the game sends it: enter, the game, leave.
std::string Send(HookCore& hook, uint32_t selfId, std::string name,
                 bool succeeded = true,
                 std::optional<HookCore::Finished>* finished = nullptr)
{
  hook.Enter(selfId, name);
  auto f = hook.Leave(succeeded);
  if (finished) {
    *finished = std::move(f);
  }
  return name;
}

std::string StorageString(const std::string& key)
{
  auto v = HooksStorage::GetSingleton().Get(key);
  return std::holds_alternative<std::string>(v) ? std::get<std::string>(v)
                                                : std::string("<none>");
}

double StorageNumber(const std::string& key)
{
  auto v = HooksStorage::GetSingleton().Get(key);
  return std::holds_alternative<double>(v) ? std::get<double>(v) : -1;
}
}

int main()
{
  // 1. A script blanks the events it is for, and only those.
  {
    auto hook = NewAnimationHook();
    hook.AddScript("function enter(ctx) { ctx.animEventName = ''; }",
                   For(0x14, 0x14, "attackStart*"));
    CHECK(Send(hook, 0x14, "attackStartLeftHand").empty());
    CHECK(Send(hook, 0x14, "bowAttackStart") == "bowAttackStart");
    CHECK(Send(hook, 0xff000001, "attackStart") == "attackStart");
  }

  // 2. Scripts run in the order they were added, each matched against the
  //    name the scripts before it left.
  {
    auto hook = NewAnimationHook();
    hook.AddScript("function enter(ctx) { ctx.animEventName = 'SkympB'; }",
                   For(std::nullopt, std::nullopt, "SkympA"));
    hook.AddScript(
      "function enter(ctx) { ctx.animEventName = ctx.animEventName + '!'; }",
      For(std::nullopt, std::nullopt, "SkympB"));
    CHECK(Send(hook, 7, "SkympA") == "SkympB!");
  }

  // 3. hooksStorage: what the client says, a script reads; what a script
  //    writes, the client reads. Undefined erases.
  {
    auto& storage = HooksStorage::GetSingleton();
    auto hook = NewAnimationHook();
    hook.AddScript(R"(
      function enter(ctx) {
        if (hooksStorage.get('test.lockpicking') === true) {
          hooksStorage.set('test.blocked', ctx.animEventName);
          ctx.animEventName = '';
        }
        const left = hooksStorage.get('test.allow') || 0;
        hooksStorage.set('test.allow', left > 1 ? left - 1 : undefined);
      })",
                   For(0x14, 0x14));
    CHECK(Send(hook, 0x14, "weaponDraw") == "weaponDraw");
    storage.Set("test.lockpicking", true);
    CHECK(Send(hook, 0x14, "weaponDraw").empty());
    CHECK(StorageString("test.blocked") == "weaponDraw");
    storage.Set("test.lockpicking", false);
    CHECK(Send(hook, 0x14, "weaponDraw") == "weaponDraw");
    storage.Set("test.allow", 2.0);
    Send(hook, 0x14, "x");
    CHECK(StorageNumber("test.allow") == 1);
    Send(hook, 0x14, "x");
    CHECK(!storage.Has("test.allow"));
  }

  // 4. ctx lives from enter to leave of one event; leave gets the result,
  //    the id and the name.
  {
    auto hook = NewAnimationHook();
    hook.AddScript(R"(
      function enter(ctx) { ctx.storage.set('at', ctx.animEventName + '@' + ctx.selfId); }
      function leave(ctx) {
        hooksStorage.set('test.leave', ctx.storage.get('at') + ':' + ctx.animationSucceeded);
      })",
                   For(std::nullopt, std::nullopt));
    Send(hook, 20, "jumpStart", false);
    CHECK(StorageString("test.leave") == "jumpStart@20:false");
    Send(hook, 21, "jumpStart", true);
    CHECK(StorageString("test.leave") == "jumpStart@21:true");
    CHECK(hook.CountKeptContexts() == 0);
  }

  // 5. Handlers: matched against the name the game got, handed back by
  //    Leave, never run here.
  {
    auto hook = NewAnimationHook();
    hook.AddScript("function enter(ctx) { ctx.animEventName = ''; }",
                   For(std::nullopt, std::nullopt, "KillMove*"));
    uint32_t all = hook.AddObserver(For(0x14, 0x14));
    uint32_t bow = hook.AddObserver(For(0x14, 0x14, "bowAttackStart"));
    uint32_t kill = hook.AddObserver(For(0x14, 0x14, "KillMove*"));

    std::optional<HookCore::Finished> f;
    Send(hook, 0x14, "bowAttackStart", true, &f);
    CHECK(f && f->observerIds == std::vector<uint32_t>({ all, bow }));
    CHECK(f && f->eventName == "bowAttackStart" && f->succeeded &&
          f->selfId == 0x14 && f->originalEventName == "bowAttackStart");
    double nowMs = static_cast<double>(
      std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch())
        .count());
    CHECK(f && f->time <= nowMs && f->time > nowMs - 5000);

    Send(hook, 0x14, "KillMoveA", false, &f);
    CHECK(f && f->observerIds == std::vector<uint32_t>({ all }));
    CHECK(f && f->eventName.empty() && !f->succeeded);
    CHECK(f && f->originalEventName == "KillMoveA");
    (void)kill;

    Send(hook, 0x15, "bowAttackStart", true, &f);
    CHECK(!f);

    hook.Remove(all);
    Send(hook, 0x14, "sneakStart", true, &f);
    CHECK(!f);
    hook.RemoveObservers();
    Send(hook, 0x14, "bowAttackStart", true, &f);
    CHECK(!f);
  }

  // 6. An event with no name runs nothing but keeps enter and leave paired,
  //    nested or not; a leave with no enter is ignored.
  {
    auto hook = NewAnimationHook();
    hook.AddScript(R"(
      function enter(ctx) { ctx.storage.set('n', ctx.animEventName); }
      function leave(ctx) { hooksStorage.set('test.nested', (hooksStorage.get('test.nested') || '') + ctx.storage.get('n') + ctx.animationSucceeded + ';'); })",
                   For(std::nullopt, std::nullopt));
    uint32_t all = hook.AddObserver(For(std::nullopt, std::nullopt));
    HooksStorage::GetSingleton().Erase("test.nested");

    std::string outer = "outer", inner = "inner", none = "";
    hook.Enter(1, outer);
    hook.Enter(1, none);
    hook.Enter(1, inner);
    auto innerDone = hook.Leave(true);
    auto noneDone = hook.Leave(true);
    auto outerDone = hook.Leave(false);
    CHECK(StorageString("test.nested") == "innertrue;outerfalse;");
    CHECK(innerDone && innerDone->eventName == "inner");
    CHECK(!noneDone);
    CHECK(outerDone && outerDone->eventName == "outer" &&
          !outerDone->succeeded);
    CHECK(!hook.Leave(true));
    CHECK(hook.CountKeptContexts() == 0);
    (void)all;
  }

  // 7. A script that throws is said and changes nothing; the next one runs.
  //    One that does not compile, or defines neither function, is refused.
  {
    errors.clear();
    auto hook = NewAnimationHook();
    hook.AddScript(
      "function enter(ctx) { ctx.animEventName = 'half'; throw new "
      "Error('boom'); }",
      For(std::nullopt, std::nullopt, "first"));
    hook.AddScript(
      "function enter(ctx) { hooksStorage.set('test.second', true); }",
      For(std::nullopt, std::nullopt));
    HooksStorage::GetSingleton().Erase("test.second");
    std::string name = Send(hook, 1, "first");
    CHECK(errors.size() == 1 && errors[0].find("boom") != std::string::npos &&
          errors[0].find("sendAnimationEvent") != std::string::npos);
    CHECK(HooksStorage::GetSingleton().Has("test.second"));
    CHECK(name == "first");

    bool threw = false;
    try {
      hook.AddScript("function enter(ctx) {", For(std::nullopt, std::nullopt));
    } catch (const std::exception& e) {
      threw =
        std::string(e.what()).find("did not compile") != std::string::npos;
    }
    CHECK(threw);
    threw = false;
    try {
      hook.AddScript("const x = 1;", For(std::nullopt, std::nullopt));
    } catch (const std::exception&) {
      threw = true;
    }
    CHECK(threw);
    CHECK(hook.CountScripts() == 2);
  }

  // 8. A script keeps its own variables from one event to the next; removing
  //    it stops it, even between its enter and its leave.
  {
    auto hook = NewAnimationHook();
    uint32_t id = hook.AddScript(R"(
      let count = 0;
      function enter(ctx) { count++; ctx.animEventName = 'n' + count; }
      function leave(ctx) { hooksStorage.set('test.leaveRan', true); })",
                                 For(std::nullopt, std::nullopt));
    CHECK(Send(hook, 1, "a") == "n1");
    CHECK(Send(hook, 1, "a") == "n2");
    std::string name = "a";
    hook.Enter(1, name);
    hook.Remove(id);
    HooksStorage::GetSingleton().Erase("test.leaveRan");
    hook.Leave(true);
    CHECK(!HooksStorage::GetSingleton().Has("test.leaveRan"));
    CHECK(hook.CountKeptContexts() == 0);
    CHECK(Send(hook, 1, "a") == "a");
  }

  // 9. A hook made on one thread runs scripts on others, recursion included
  //    (QuickJS measures its stack from the thread that calls it).
  {
    auto hook = NewAnimationHook();
    hook.AddScript(R"(
      function depth(n) { return n === 0 ? 0 : 1 + depth(n - 1); }
      function enter(ctx) { ctx.animEventName = 'd' + depth(100); })",
                   For(std::nullopt, std::nullopt));
    std::string got;
    errors.clear();
    std::thread t([&] { got = Send(hook, 1, "a"); });
    t.join();
    CHECK(got == "d100");
    CHECK(errors.empty());
  }

  // 9b. A script that recurses without end is stopped with a RangeError
  //     before the thread runs out of stack, whatever stack the thread has
  //     (a Windows thread has 1 MB, QuickJS's own default limit). Run it
  //     nested in a second event on the same thread too.
  {
    auto hook = NewAnimationHook();
    hook.AddScript(R"(
      function deep(n) { return deep(n + 1) + 1; }
      function enter(ctx) {
        try { deep(0); ctx.animEventName = 'returned'; }
        catch (e) { ctx.animEventName = e instanceof RangeError ? 'stopped' : 'other'; }
      })",
                   For(std::nullopt, std::nullopt, "deep"));
    std::string got, nested;
    std::thread t([&] {
      got = Send(hook, 1, "deep");
      hook.Enter(1, nested = "outer");
      std::string inner = "deep";
      hook.Enter(1, inner);
      hook.Leave(true);
      hook.Leave(true);
      nested = inner;
    });
    t.join();
    CHECK(got == "stopped");
    CHECK(nested == "stopped");
  }

  // 10. Many game threads at once: every event runs every script exactly
  //     once, enter and leave pair on each thread, nothing is left kept.
  {
    errors.clear();
    auto hook = NewAnimationHook();
    hook.AddScript(R"(
      let entered = 0, left = 0;
      function enter(ctx) {
        entered++;
        ctx.storage.set('me', ctx.selfId);
        if (ctx.animEventName === 'block') ctx.animEventName = '';
      }
      function leave(ctx) {
        left++;
        if (ctx.storage.get('me') !== ctx.selfId) hooksStorage.set('test.mixed', true);
        hooksStorage.set('test.counts', entered + '/' + left);
      })",
                   For(std::nullopt, std::nullopt));
    hook.AddObserver(For(std::nullopt, std::nullopt, "attackStart"));
    HooksStorage::GetSingleton().Erase("test.mixed");

    constexpr int kThreads = 8, kEvents = 20000;
    std::atomic<int> blockedRight = 0, handedBack = 0;
    std::vector<std::thread> threads;
    auto start = std::chrono::steady_clock::now();
    for (int t = 0; t < kThreads; ++t) {
      threads.emplace_back([&, t] {
        for (int i = 0; i < kEvents; ++i) {
          std::optional<HookCore::Finished> f;
          const char* name = i % 3 == 0 ? "block" : "attackStart";
          std::string out = Send(hook, 100 + t, name, true, &f);
          if ((i % 3 == 0) == out.empty()) {
            ++blockedRight;
          }
          if (f) {
            ++handedBack;
          }
        }
      });
    }
    for (auto& t : threads) {
      t.join();
    }
    auto took = std::chrono::steady_clock::now() - start;
    constexpr int kTotal = kThreads * kEvents;
    int expectedHanded = kThreads * (kEvents - (kEvents + 2) / 3);
    CHECK(blockedRight == kTotal);
    CHECK(handedBack == expectedHanded);
    CHECK(StorageString("test.counts") ==
          std::to_string(kTotal) + "/" + std::to_string(kTotal));
    CHECK(!HooksStorage::GetSingleton().Has("test.mixed"));
    CHECK(hook.CountKeptContexts() == 0);
    CHECK(errors.empty());
    std::printf(
      "%d events on %d threads, one script with enter and leave: %.2f "
      "microseconds an event\n",
      kTotal, kThreads,
      std::chrono::duration<double, std::micro>(took).count() / kTotal);
  }

  // 11. add and take in one step: the client counting while game threads
  //     take, never one lost or one extra.
  {
    auto& storage = HooksStorage::GetSingleton();
    auto hook = NewAnimationHook();
    hook.AddScript(R"(
      function enter(ctx) {
        if (!hooksStorage.take('test.allowed')) ctx.animEventName = '';
      })",
                   For(std::nullopt, std::nullopt));
    storage.Erase("test.allowed");
    constexpr int kAdds = 50000, kTakers = 4;
    std::atomic<int> played = 0;
    std::atomic<bool> adding = true;
    std::vector<std::thread> takers;
    for (int t = 0; t < kTakers; ++t) {
      takers.emplace_back([&] {
        while (adding || storage.Has("test.allowed")) {
          if (!Send(hook, 1, "idle").empty()) {
            ++played;
          }
        }
      });
    }
    for (int i = 0; i < kAdds; ++i) {
      storage.Add("test.allowed", 1);
    }
    adding = false;
    for (auto& t : takers) {
      t.join();
    }
    CHECK(played == kAdds);
    CHECK(!storage.Has("test.allowed"));
    storage.Set("test.flag", true);
    CHECK(storage.Take("test.flag") && !storage.Take("test.flag"));
    CHECK(storage.Add("test.n", 2) == 2 && storage.Add("test.n", -2) == 0 &&
          !storage.Has("test.n"));
  }

  // 12. append and pop: lines from game threads, none lost while the client
  //     pops between them.
  {
    auto& storage = HooksStorage::GetSingleton();
    auto hook = NewAnimationHook();
    hook.AddScript("function enter(ctx) { hooksStorage.append('test.lines', "
                   "ctx.animEventName + ';'); }",
                   For(std::nullopt, std::nullopt));
    storage.Erase("test.lines");
    constexpr int kThreads = 4, kEvents = 5000;
    std::atomic<bool> running = true;
    std::string got;
    std::thread popper([&] {
      while (running || storage.Has("test.lines")) {
        auto v = storage.Pop("test.lines");
        if (std::holds_alternative<std::string>(v)) {
          got += std::get<std::string>(v);
        }
      }
    });
    std::vector<std::thread> senders;
    for (int t = 0; t < kThreads; ++t) {
      senders.emplace_back([&] {
        for (int i = 0; i < kEvents; ++i) {
          Send(hook, 1, "e");
        }
      });
    }
    for (auto& t : senders) {
      t.join();
    }
    running = false;
    popper.join();
    CHECK(got.size() == static_cast<size_t>(kThreads * kEvents * 2));
    CHECK(!storage.Has("test.lines"));
    CHECK(std::holds_alternative<std::monostate>(storage.Pop("test.lines")));
  }

  // 13. One thread, the usual case: what an event costs the game thread.
  {
    auto hook = NewAnimationHook();
    hook.AddScript("function enter(ctx) { if (hooksStorage.get('test.off')) "
                   "ctx.animEventName = ''; }",
                   For(0x14, 0x14, "attackStart*"));
    hook.AddObserver(For(0x14, 0x14));
    constexpr int kEvents = 200000;
    auto start = std::chrono::steady_clock::now();
    for (int i = 0; i < kEvents; ++i) {
      Send(hook, 0x14, "attackStartRightHand");
    }
    auto took = std::chrono::steady_clock::now() - start;
    std::printf("%d events on one thread, one script and one handler: %.2f "
                "microseconds an event\n",
                kEvents,
                std::chrono::duration<double, std::micro>(took).count() /
                  kEvents);
    CHECK(true);
  }

  // 14. A hook let go of between an enter and its leave frees what it kept.
  {
    auto hook = std::make_unique<HookCore>(
      "sendAnimationEvent", "animEventName", "animationSucceeded",
      [](const std::string& e) { errors.push_back(e); });
    hook->AddScript("function leave(ctx) {}", For(std::nullopt, std::nullopt));
    std::string name = "a";
    hook->Enter(1, name);
    CHECK(hook->CountKeptContexts() == 1);
    hook.reset();
    CHECK(true);
  }

  std::printf("%d passed, %d failed\n", passed, failed);
  return failed ? 1 : 0;
}
