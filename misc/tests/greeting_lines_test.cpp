// Thornswood #9537: an NPC says each hello once per approach.
// See skyrim-platform/src/platform_lib/GreetingLines.h.
//
// Runs the rule the native patch runs, over a stand-in for the game's
// greeting check: an AI update every tenth of a second, the game's 5 second
// timer, and a carriage driver's lines with their rests. No game, DLL, user
// data or game assets are involved.
#include "GreetingLines.h"
#include <cstdio>
#include <map>

namespace G = GreetingLines;
int failed = 0;
#define CHECK(x) do { if (!(x)) { ++failed; std::printf("FAIL line %d: %s\n", __LINE__, #x); } else { std::printf("PASS %s\n", #x); } } while (0)

namespace {
struct Line { std::uint32_t id; double rest; };  // rest in real seconds

// The driver's three lines, half a game hour each, then a commoner's hello
// for the time of day, with no rest. timeScale is game time over real time.
struct Driver
{
  explicit Driver(double timeScale)
    : lines{ { 0x9de57, 1800 / timeScale }, { 0x9de8c, 1800 / timeScale },
             { 0xc41dc, 1800 / timeScale }, { 0x2846f, 0 } } {}
  std::vector<Line> lines;
  std::map<std::uint32_t, double> restedAt;
  std::map<std::uint32_t, int> times;
  double timer = 0;
  int picks = 0;

  std::uint32_t Pick(double now)
  {
    ++picks;
    for (const auto& line : lines) {
      const auto it = restedAt.find(line.id);
      if (it == restedAt.end() || now >= it->second) return line.id;
    }
    return 0;
  }
  bool Say(std::uint32_t id, double now)
  {
    ++times[id];
    for (const auto& line : lines)
      if (line.id == id && line.rest > 0) restedAt[id] = now + line.rest;
    timer = 5;
    return true;
  }
  int Most() const
  {
    int most = 0;
    for (const auto& [id, n] : times) most = n > most ? n : most;
    return most;
  }
};

// Somebody stands next to the driver for this many seconds.
void Stand(Driver& d, G::Said* said, double from, double seconds)
{
  for (double now = from; now < from + seconds; now += 0.1) {
    d.timer -= 0.1;
    if (d.timer > 0) continue;
    std::uint32_t line = 0;
    if (said) {
      G::Hello(*said, 1, [&] { return line = d.Pick(now); },
               [&] { return d.Say(line, now); }, [&] { d.timer = 5; });
    } else if ((line = d.Pick(now))) {
      d.Say(line, now);
    }
  }
}
}

int main()
{
  // The bytes are the game's: the call goes to 37367, and only they match.
  {
    std::vector<std::uint8_t> check(G::kSiteOffset + G::kSite.size());
    std::memcpy(check.data() + G::kSiteOffset, G::kSite.data(), G::kSite.size());
    CHECK(G::Matches(check.data()));
    CHECK(check[G::kCallOffset] == 0xe8);
    std::int32_t relative;
    std::memcpy(&relative, check.data() + G::kCallOffset + 1, sizeof(relative));
    CHECK(G::kCheckRva + G::kCallOffset + 5 + relative == G::kSayRva);
    check[G::kCallOffset + 1] ^= 1;
    CHECK(!G::Matches(check.data()));
  }

  // As the game does it, five minutes beside a driver on a real time clock:
  // the line without a rest is said over and over.
  {
    Driver d(1);
    Stand(d, nullptr, 0, 300);
    std::printf("     unpatched: the same line %d times\n", d.Most());
    CHECK(d.times[0x2846f] > 50);
  }

  // With the rule, each line is said once, however long somebody stays and
  // whatever the clock, and the pick keeps the game's 5 second pace.
  for (double timeScale : { 1.0, 20.0 }) {
    Driver d(timeScale);
    G::Said said;
    Stand(d, &said, 0, 3600);
    CHECK(d.times.size() == 4);
    CHECK(d.Most() == 1);
    CHECK(d.picks <= 3600 / 5 + 1);

    // They walk off and come back: the driver greets them again.
    said.Forget(1);
    Stand(d, &said, 3600, 60);
    CHECK(d.times[0x9de57] == 2);
    CHECK(d.Most() == 2);
  }

  // A line that did not start was not said, and no line is no hello.
  {
    G::Said said;
    int says = 0, rests = 0;
    CHECK(G::Hello(said, 1, [] { return 7u; }, [&] { ++says; return false; }, [&] { ++rests; }));
    CHECK(!said.Has(1, 7) && says == 1 && rests == 0);
    CHECK(G::Hello(said, 1, [] { return 0u; }, [&] { ++says; return true; }, [&] { ++rests; }));
    CHECK(says == 1 && rests == 0 && said.Actors().empty());
    CHECK(G::Hello(said, 1, [] { return 7u; }, [&] { ++says; return true; }, [&] { ++rests; }));
    CHECK(!G::Hello(said, 1, [] { return 7u; }, [&] { ++says; return true; }, [&] { ++rests; }));
    CHECK(says == 2 && rests == 1);
    // What one NPC said is still new from another.
    CHECK(G::Hello(said, 2, [] { return 7u; }, [&] { ++says; return true; }, [&] { ++rests; }));
    CHECK(says == 3 && said.Actors().size() == 2);
    said.Forget(1);
    CHECK(!said.Has(1, 7) && said.Has(2, 7));
  }

  // When an approach ends.
  CHECK(!G::ApproachOver(true, 100, 150));
  CHECK(!G::ApproachOver(true, 160, 150));
  CHECK(G::ApproachOver(true, 301, 150));
  CHECK(G::ApproachOver(false, 0, 150));

  std::printf("%s\n", failed ? "FAIL" : "PASS all");
  return failed ? 1 : 0;
}
