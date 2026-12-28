#pragma once
// TEMPORARY Thornswood #10724: where a plugin's call into the game goes
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

// Nanoseconds on the clock every mark is read from.
inline int64_t NativeCallNow()
{
  return std::chrono::duration_cast<std::chrono::nanoseconds>(
           std::chrono::steady_clock::now().time_since_epoch())
    .count();
}

/*
  THORNSWOOD PATCH (#10724): where the time of a plugin's call into the game
  goes. On one PC every handler that asks the game something costs 3 to 8
  times what it costs on three others with the same mods. Each call is handed
  from the plugins' thread to the game's thread and waited for
  (SkyrimPlatform::PushToWorkerAndWait), so its time is timed in four parts:
  the way there, the game's own function, the way back, and the rest, which
  is reading the arguments and the answer. Every 30 seconds one "[native]"
  line in skyrim-platform.log gives the four, the dearest functions and the
  processors both threads ran on. Only the plugins' thread touches it: the
  game's thread writes its marks before it wakes the plugins' thread. It is
  taken out once #10724 is closed.
*/
class NativeCallTimes
{
public:
  // Times in nanoseconds, processors by number.
  struct Call
  {
    int64_t begin = 0;
    int64_t handedOver = 0;
    int64_t gameBegan = 0;
    int64_t gameEnded = 0;
    int64_t gotBack = 0;
    int64_t end = 0;
    uint32_t pluginProcessor = 0;
    uint32_t gameProcessor = 0;
  };

  static constexpr int64_t kEvery = 30'000'000'000;

  void Add(std::string_view className, std::string_view functionName,
           const Call& call)
  {
    if (!since) {
      since = call.begin;
    }
    const int64_t there = call.gameBegan - call.handedOver;
    const int64_t game = call.gameEnded - call.gameBegan;
    const int64_t back = call.gotBack - call.gameEnded;
    const int64_t whole = call.end - call.begin;
    ++calls;
    sums[0] += there;
    sums[1] += game;
    sums[2] += back;
    sums[3] += whole - there - game - back;
    longest = (std::max)(longest, whole);

    key.assign(className);
    key += '.';
    key += functionName;
    auto& one = byFunction[key];
    ++one.calls;
    one.whole += whole;
    one.game += game;

    ++onPlugin[call.pluginProcessor % kProcessors];
    ++onGame[call.gameProcessor % kProcessors];
  }

  // The line for the last 30 seconds, or nothing while they are not over.
  std::string Line(int64_t now)
  {
    if (!since || now - since < kEvery) {
      return {};
    }
    std::string line = "[native] " + std::to_string(calls) + " calls in " +
      std::to_string((now - since) / 1'000'000'000) + " s, ms: there " +
      Ms(sums[0]) + ", in the game " + Ms(sums[1]) + ", back " + Ms(sums[2]) +
      ", the rest " + Ms(sums[3]) + "; longest " + Ms(longest) +
      "; dearest (ms, of it in the game, calls):";

    std::vector<std::pair<std::string, One>> all(byFunction.begin(),
                                                 byFunction.end());
    const auto shown = (std::min<size_t>)(all.size(), 8);
    std::partial_sort(all.begin(), all.begin() + shown, all.end(),
                      [](const auto& a, const auto& b) {
                        return a.second.whole > b.second.whole;
                      });
    for (size_t i = 0; i < shown; ++i) {
      line += (i ? ", " : " ") + all[i].first + " " + Ms(all[i].second.whole) +
        " " + Ms(all[i].second.game) + " " +
        std::to_string(all[i].second.calls);
    }
    line += "; processors (number:share), plugins " + Shares(onPlugin) +
      ", game " + Shares(onGame);
    *this = NativeCallTimes();
    return line;
  }

private:
  static constexpr size_t kProcessors = 64;

  struct One
  {
    uint64_t calls = 0;
    int64_t whole = 0;
    int64_t game = 0;
  };

  static std::string Ms(int64_t nanoseconds)
  {
    char text[32];
    std::snprintf(text, sizeof(text), "%.1f", nanoseconds / 1e6);
    return text;
  }

  std::string Shares(const std::array<uint64_t, kProcessors>& counts) const
  {
    std::string text;
    for (size_t i = 0; i < kProcessors; ++i) {
      if (counts[i] * 100 >= calls) {
        text += (text.empty() ? "" : " ") + std::to_string(i) + ":" +
          std::to_string(counts[i] * 100 / calls) + "%";
      }
    }
    return text;
  }

  int64_t since = 0;
  uint64_t calls = 0;
  int64_t longest = 0;
  std::array<int64_t, 4> sums{};
  std::array<uint64_t, kProcessors> onPlugin{}, onGame{};
  std::unordered_map<std::string, One> byFunction;
  std::string key;
};
// END TEMPORARY Thornswood #10724
