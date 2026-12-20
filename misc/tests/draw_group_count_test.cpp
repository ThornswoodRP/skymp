// Thornswood #8967: the bookkeeping of the draw group trace. See
// skyrim-platform/src/platform_lib/DrawGroupCount.h. No game, DLL, user data
// or game assets are involved.
#include "DrawGroupCount.h"
#include <cstdio>

namespace C = DrawGroupCount;
int failed = 0;
#define CHECK(x) do { if (!(x)) { ++failed; std::printf("FAIL line %d: %s\n", __LINE__, #x); } else { std::printf("PASS %s\n", #x); } } while (0)

int main()
{
  // A line is due when a pass reaches half the table, seven eighths, the
  // last slot, and the first slot past it; at no other count.
  CHECK(C::Due(0) == C::Report::None);
  CHECK(C::Due(254) == C::Report::None);
  CHECK(C::Due(255) == C::Report::Half);
  CHECK(C::Due(447) == C::Report::Near);
  CHECK(C::Due(511) == C::Report::Last);
  CHECK(C::Due(512) == C::Report::Past);
  CHECK(C::Due(513) == C::Report::None);
  int due = 0;
  for (std::uint32_t i = 0; i < 2000; ++i)
    due += C::Due(i) != C::Report::None;
  CHECK(due == 4);

  // The pass that ran out on 13 Dec: owners counted whole, most first, ties
  // by owner.
  {
    C::Slots s;
    for (std::uint32_t i = 0; i <= 512; ++i)
      s.Take(i, i < 300 ? 7 : (i < 450 ? 3 : 5));
    const auto top = s.Top(512, 12);
    CHECK(top.size() == 3);
    CHECK(top[0].first == 7 && top[0].second == 300);
    CHECK(top[1].first == 3 && top[1].second == 150);
    CHECK(top[2].first == 5 && top[2].second == 63);
    CHECK(s.Owners(512) == 3);
    CHECK(s.Top(512, 1).size() == 1);
  }

  // A new pass writes over the last from slot 0; only slots up to the count
  // are read, so the last pass's owners never show.
  {
    C::Slots s;
    for (std::uint32_t i = 0; i < 400; ++i)
      s.Take(i, 9);
    for (std::uint32_t i = 0; i < 10; ++i)
      s.Take(i, 4);
    const auto top = s.Top(9, 12);
    CHECK(top.size() == 1);
    CHECK(top[0].first == 4 && top[0].second == 10);
  }

  // Slots another accumulator class took (the trace sees no start for them)
  // are counted as unseen, not as whoever held them in an earlier pass.
  {
    C::Slots s;
    for (std::uint32_t i = 0; i < 100; ++i)
      s.Take(i, 9);
    s.Take(0, 1);
    s.Take(1, 1);
    s.Take(5, 2);
    const auto top = s.Top(5, 12);
    CHECK(top.size() == 3);
    CHECK(top[0].first == C::Slots::kUnseen && top[0].second == 3);
    CHECK(top[1].first == 1 && top[1].second == 2);
    CHECK(top[2].first == 2 && top[2].second == 1);
  }

  // Ties come out in owner order, the same every time.
  {
    C::Slots s;
    s.Take(0, 8);
    s.Take(1, 6);
    s.Take(2, 8);
    s.Take(3, 6);
    const auto top = s.Top(3, 12);
    CHECK(top.size() == 2);
    CHECK(top[0].first == 6 && top[1].first == 8);
  }

  // Slots far past the table are not kept, and asking for them is safe.
  {
    C::Slots s;
    s.Take(0, 1);
    s.Take(C::Slots::kKept + 10, 2);
    CHECK(s.Top(C::Slots::kKept + 10, 12).size() == 2);
  }

  std::printf("%s\n", failed ? "FAILED" : "ALL PASSED");
  return failed ? 1 : 0;
}
