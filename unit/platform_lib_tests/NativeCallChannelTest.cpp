#include <catch2/catch_all.hpp>

#include "NativeCallChannel.h"
#include <chrono>
#include <stdexcept>
#include <thread>

TEST_CASE("The plugin can only call during an update", "[NativeCallChannel]")
{
  NativeCallChannel calls;
  bool ran = false;
  REQUIRE_THROWS_AS(calls.Call([&] { ran = true; }), std::logic_error);
  calls.Begin();
  calls.Finish(); // The plugin returned before the game reached Serve.
  calls.Serve();
  REQUIRE_THROWS_AS(calls.Call([&] { ran = true; }), std::logic_error);
  REQUIRE_FALSE(ran);
}

TEST_CASE("Each call runs once on the game thread and returns its own answer",
          "[NativeCallChannel]")
{
  NativeCallChannel calls;
  const auto game = std::this_thread::get_id();
  int count = 0;
  bool wrongThread = false;
  bool wrongResult = false;
  for (int frame = 0; frame < 4; ++frame) {
    calls.Begin();
    std::thread plugin([&] {
      for (int i = 0; i < 1000; ++i) {
        int result = -1;
        calls.Call([&] {
          wrongThread |= std::this_thread::get_id() != game;
          ++count;
          result = 2 * i + frame;
        });
        wrongResult |= result != 2 * i + frame;
      }
      calls.Finish();
    });
    calls.Serve();
    plugin.join();
    REQUIRE(count == 1000 * (frame + 1));
  }
  REQUIRE_FALSE(wrongThread);
  REQUIRE_FALSE(wrongResult);
}

TEST_CASE("Both sides can sleep, a failed call is returned, and the next runs",
          "[NativeCallChannel]")
{
  NativeCallChannel calls;
  bool caught = false;
  int answer = 0;
  calls.Begin();
  std::thread plugin([&] {
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
    try {
      calls.Call([] {
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
        throw std::range_error("outside range");
      });
    } catch (const std::range_error&) {
      caught = true;
    }
    calls.Call([&] { answer = 17; });
    calls.Finish();
  });
  calls.Serve();
  plugin.join();
  REQUIRE(caught);
  REQUIRE(answer == 17);
}
