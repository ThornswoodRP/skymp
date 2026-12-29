// Thornswood #10536. Which way a server NPC's spell is sent (SpellAim.h in
// skyrim-platform/src/platform_lib).
//
//     g++ -std=c++20 -I skyrim-platform/src/platform_lib \
//       misc/tests/spell_aim_test.cpp -o /tmp/spell-aim && /tmp/spell-aim
#include "SpellAim.h"
#include <cstdio>

int failed = 0;
void Near(const char* what, float got, float want)
{
  const bool ok = std::fabs(got - want) < 0.0001f;
  failed += !ok;
  std::printf("%s %s: %f\n", ok ? "PASS" : "FAIL", what, got);
}

int main()
{
  constexpr float kQuarter = 1.5707963f;
  Near("north is no turn", SpellAim::Towards(0, 100, 0).z, 0);
  Near("east is a quarter turn", SpellAim::Towards(100, 0, 0).z, kQuarter);
  Near("west is a quarter turn back", SpellAim::Towards(-100, 0, 0).z,
       -kQuarter);
  Near("level", SpellAim::Towards(30, 40, 0).x, 0);
  Near("up is below zero", SpellAim::Towards(30, 40, 50).x, -kQuarter / 2);
  Near("down is above it", SpellAim::Towards(30, 40, -50).x, kQuarter / 2);
  return failed ? 1 : 0;
}
