#include <catch2/catch_all.hpp>

#include "ConsumedValueEffects.h"

// THORNSWOOD PATCH (Thornswood #8410): which value changes the person's own
// game leaves to the server.

using ConsumedValueEffects::LeftToServer;
using ConsumedValueEffects::Source;
using ConsumedValueEffects::Value;

TEST_CASE("What a person drinks or eats changes their health, stamina and "
          "magicka on the server only",
          "[ConsumedValueEffects]")
{
  for (auto source : { Source::Potion, Source::Ingredient }) {
    for (auto value : { Value::Health, Value::Stamina, Value::Magicka }) {
      REQUIRE(LeftToServer(true, true, source, value));
    }
  }
}

TEST_CASE("Its other values stay in the game", "[ConsumedValueEffects]")
{
  REQUIRE_FALSE(LeftToServer(true, true, Source::Potion, Value::Other));
  REQUIRE_FALSE(LeftToServer(true, true, Source::Ingredient, Value::Other));
}

TEST_CASE("A spell, a poison by somebody else and an effect on somebody else "
          "stay in the game",
          "[ConsumedValueEffects]")
{
  // A spell or enchantment the person casts on themselves.
  REQUIRE_FALSE(LeftToServer(true, true, Source::Other, Value::Health));
  // Somebody else's poisoned blade on the person.
  REQUIRE_FALSE(LeftToServer(true, false, Source::Potion, Value::Health));
  // The person's poisoned blade on somebody else.
  REQUIRE_FALSE(LeftToServer(false, true, Source::Potion, Value::Health));
}

TEST_CASE("A weapon's enchantment changes a person's health, stamina and "
          "magicka on the server only, whoever struck",
          "[ConsumedValueEffects]")
{
  for (const bool byThePerson : { true, false }) {
    for (auto value : { Value::Health, Value::Stamina, Value::Magicka }) {
      REQUIRE(LeftToServer(true, byThePerson, Source::Weapon, value));
      // On anybody else it is only that game's copy of them.
      REQUIRE_FALSE(LeftToServer(false, byThePerson, Source::Weapon, value));
    }
    // Frost's slowness is the person's own game's to show.
    REQUIRE_FALSE(
      LeftToServer(true, byThePerson, Source::Weapon, Value::Other));
  }
}
