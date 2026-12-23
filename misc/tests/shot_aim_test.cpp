// Thornswood #10192: a server NPC's arrow flies at whoever the server says.
// See skyrim-platform/src/platform_lib/ShotAim.h.
//
// Checks the bytes the patch looks for against where the game's own calls go
// in 1.6.1170, and the list of aims. No game, DLL, user data or game assets
// are involved.
#include "ShotAim.h"
#include <cstdio>
#include <vector>

namespace S = ShotAim;
int failed = 0;
#define CHECK(x)                                                              \
  do {                                                                        \
    if (!(x)) {                                                               \
      ++failed;                                                               \
      std::printf("FAIL line %d: %s\n", __LINE__, #x);                        \
    } else {                                                                  \
      std::printf("PASS %s\n", #x);                                           \
    }                                                                         \
  } while (0)

int main()
{
  std::vector<std::uint8_t> fire(S::kGetTargetSiteOffset +
                                 S::kGetTargetSite.size());
  std::memcpy(fire.data() + S::kInCombatSiteOffset, S::kInCombatSite.data(),
              S::kInCombatSite.size());
  std::memcpy(fire.data() + S::kGetTargetSiteOffset, S::kGetTargetSite.data(),
              S::kGetTargetSite.size());
  CHECK(S::Matches(fire.data()));

  // The two calls replaced are the game's calls to those functions.
  CHECK(fire[S::kInCombatCall] == 0xe8);
  CHECK(S::CallTarget(S::kFireRva + S::kInCombatCall,
                      fire.data() + S::kInCombatCall) == S::kInCombatRva);
  CHECK(fire[S::kGetTargetCall] == 0xe8);
  CHECK(S::CallTarget(S::kFireRva + S::kGetTargetCall,
                      fire.data() + S::kGetTargetCall) == S::kGetTargetRva);

  // Another game's bytes at either place stop the patch.
  ++fire[S::kInCombatCall + 1];
  CHECK(!S::Matches(fire.data()));
  --fire[S::kInCombatCall + 1];
  ++fire[S::kGetTargetCall + 1];
  CHECK(!S::Matches(fire.data()));

  // An aim is for its own shooter and for one shot.
  S::Aims aims;
  CHECK(aims.Take(0xff000800) == 0);
  aims.Set(0xff000800, 0x14);
  CHECK(aims.Take(0xff000801) == 0);
  CHECK(aims.Take(0xff000800) == 0x14);
  CHECK(aims.Take(0xff000800) == 0);
  // The last one named counts, and 0 takes it away.
  aims.Set(0xff000800, 0x14);
  aims.Set(0xff000800, 0xff000802);
  CHECK(aims.Take(0xff000800) == 0xff000802);
  aims.Set(0xff000800, 0x14);
  aims.Set(0xff000800, 0);
  CHECK(aims.Take(0xff000800) == 0);
  return failed ? 1 : 0;
}
