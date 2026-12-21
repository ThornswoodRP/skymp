// Thornswood #9069 (upstream skymp issue 1314): which of the game's container
// changes reach the scripts as containerChanged, and the log line that counts
// the rest. See skyrim-platform/src/platform_lib/PersonContainerChanges.h. No
// game, DLL, user data or game assets are involved.
#include "PersonContainerChanges.h"
#include <cstdio>
#include <string>

namespace C = PersonContainerChanges;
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
  // The person's own pack on either side reaches the scripts: a drop
  // (person to the world), a pickup (the world to the person), a take from
  // a chest, a put into one, a gift to and from an NPC, a craft's spend and
  // make, a lockpick that breaks (person to nothing).
  CHECK(C::Involves(0x14, 0));
  CHECK(C::Involves(0, 0x14));
  CHECK(C::Involves(0x000A6EFE, 0x14));
  CHECK(C::Involves(0x14, 0x000A6EFE));
  CHECK(C::Involves(0x14, 0x14));

  // Nothing else does: an NPC's levelled pack re-rolled on a level up
  // (items out to nothing and in from nothing), a chest or an NPC the
  // server fills, an NPC taking from a chest, another person's copy (a
  // local NPC, never 0x14), and an event with neither side.
  CHECK(!C::Involves(0x0001A694, 0));
  CHECK(!C::Involves(0, 0x0001A694));
  CHECK(!C::Involves(0xFF000801, 0xFF000802));
  CHECK(!C::Involves(0xFF000ABC, 0));
  CHECK(!C::Involves(0, 0));
  // Ids near the person's are other references.
  CHECK(!C::Involves(0x13, 0x15));
  CHECK(!C::Involves(0x114, 0x14000000));

  // A level up's flood: thousands of changes in one moment write one line,
  // the first, and nothing more until a minute has passed.
  {
    C::LeftOut l;
    std::string first = l.Add(1000);
    CHECK(first ==
          "containerChanged: 1 change(s) between other containers "
          "not sent to scripts, 1 since start");
    int lines = 0;
    for (int i = 0; i < 5000; ++i)
      lines += !l.Add(1000 + i / 100).empty();
    CHECK(lines == 0);
    CHECK(l.Total() == 5001);
    CHECK(l.Add(1000 + C::LeftOut::kEveryMs - 1).empty());
    std::string next = l.Add(1000 + C::LeftOut::kEveryMs);
    CHECK(next ==
          "containerChanged: 5002 change(s) between other "
          "containers not sent to scripts in the last 60 s, 5003 "
          "since start");
    CHECK(l.Total() == 5003);
    // After the line the count starts again, the total does not.
    CHECK(l.Add(1000 + C::LeftOut::kEveryMs + 5).empty());
    std::string third = l.Add(1000 + 3 * C::LeftOut::kEveryMs);
    CHECK(third ==
          "containerChanged: 2 change(s) between other containers "
          "not sent to scripts in the last 120 s, 5005 since start");
  }

  std::printf(failed ? "FAILED %d\n" : "all passed\n", failed);
  return failed ? 1 : 0;
}
