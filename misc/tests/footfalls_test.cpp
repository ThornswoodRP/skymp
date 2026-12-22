// Which footfalls the game plays (Thornswood #9533). Footfalls.h has no game
// types, so this runs the same check the platform runs.
#include "Footfalls.h"
#include <cstdio>

int failed = 0;
#define CHECK(x)                                                              \
  do {                                                                        \
    if (!(x)) {                                                               \
      ++failed;                                                               \
      std::printf("FAIL line %d: %s\n", __LINE__, #x);                        \
    }                                                                         \
  } while (0)

int main()
{
  using Footfalls::AreSilent;

  // A body no script faded, and one brought back at once, setAlpha(1, false).
  CHECK(!AreSilent(1.f, false));
  CHECK(!AreSilent(3.f, false));

  // Out of sight: at once, setAlpha(0, false), and by a fade.
  CHECK(AreSilent(2.f, false));
  CHECK(AreSilent(0.f, false));

  // Seen a little is still seen: a ghost keeps its steps.
  CHECK(!AreSilent(2.3f, false));
  CHECK(!AreSilent(0.3f, false));

  // Feet that touch nothing.
  CHECK(AreSilent(1.f, true));
  CHECK(AreSilent(2.f, true));

  if (!failed)
    std::printf("footfalls: all checks passed\n");
  return failed ? 1 : 0;
}
