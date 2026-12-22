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

// What Actor::UpdateAlpha (id 38721) draws a body at: the script's alpha times
// what the Invisibility actor value (54) leaves, a hundredth off for each
// point. A potion or a spell of invisibility raises that value and never
// touches alphaMult.
float DrawnAlpha(float alphaMult, float invisibility)
{
  // Divided, which is exact at 100. Times 0.01f is not, and a compiler that
  // fuses it with the subtraction (Clang does) leaves 2e-8.
  const float left = 1.f - invisibility / 100.f;
  return Footfalls::ScriptAlpha(alphaMult) *
    (left < 0.f     ? 0.f
       : left > 1.f ? 1.f
                    : left);
}

int main()
{
  using Footfalls::AreSilent;

  // A body no script faded, and one brought back at once, setAlpha(1, false).
  CHECK(!AreSilent(1.f, false));
  CHECK(!AreSilent(3.f, false));

  // Somebody invisible by a potion or a spell is not drawn either, and is
  // still heard walking, as Skyrim has it: hearing them is part of sneaking.
  constexpr float kNoScript = 1.f;
  CHECK(DrawnAlpha(kNoScript, 100.f) == 0.f);
  CHECK(!AreSilent(kNoScript, false));

  // Out of sight by a script: at once, setAlpha(0, false), and by a fade.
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
