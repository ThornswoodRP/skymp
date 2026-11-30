#include <catch2/catch_all.hpp>

#include "TextDisplayNames.h"

// THORNSWOOD PATCH (Thornswood #7169): the names that keep two items of one
// record apart in the game's pack.

using TextDisplayNames::Name;
using TextDisplayNames::TellApart;

TEST_CASE("Two deeds named for two properties are two items",
          "[TextDisplayNames]")
{
  REQUIRE(
    TellApart(Name{ true, "Deed to Test A" }, Name{ true, "Deed to Test B" }));
}

TEST_CASE("Two deeds with the same name are one stack", "[TextDisplayNames]")
{
  REQUIRE_FALSE(
    TellApart(Name{ true, "Deed to Test A" }, Name{ true, "Deed to Test A" }));
}

TEST_CASE("Names that differ only in case are two items", "[TextDisplayNames]")
{
  REQUIRE(TellApart(Name{ true, "Key to Honeyside" },
                    Name{ true, "key to Honeyside" }));
}

TEST_CASE("A set name and a name the game gives are two items",
          "[TextDisplayNames]")
{
  REQUIRE(TellApart(Name{ true, "Deed to Test A" }, Name{ false, "Deed" }));
  REQUIRE(TellApart(Name{ false, "" }, Name{ true, "Deed to Test A" }));
}

TEST_CASE("Names from quests are left to the game", "[TextDisplayNames]")
{
  REQUIRE_FALSE(TellApart(Name{ false, "Amulet" }, Name{ false, "Ring" }));
  REQUIRE_FALSE(TellApart(Name{ false, nullptr }, Name{ false, "Ring" }));
}

TEST_CASE("A set name with no text reads as empty", "[TextDisplayNames]")
{
  REQUIRE_FALSE(TellApart(Name{ true, nullptr }, Name{ true, "" }));
  REQUIRE(TellApart(Name{ true, nullptr }, Name{ true, "Deed" }));
}
