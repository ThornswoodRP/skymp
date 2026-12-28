#include <catch2/catch_all.hpp>

#include "QuietCasters.h"

// THORNSWOOD PATCH (Thornswood #9823): the characters whose spells make no
// sound.

TEST_CASE("Only a caster on the list is quiet, until taken off it",
          "[QuietCasters]")
{
  const uint32_t me = 0x14;
  const uint32_t other = 0xff000abc;
  QuietCasters l;
  REQUIRE_FALSE(l.Has(me));
  l.Set(me, true);
  l.Set(me, true);
  REQUIRE(l.Has(me));
  REQUIRE_FALSE(l.Has(other));
  REQUIRE(l.Size() == 1);
  l.Set(other, false);
  REQUIRE(l.Size() == 1);
  l.Set(me, false);
  REQUIRE_FALSE(l.Has(me));
  REQUIRE(l.Size() == 0);
}
