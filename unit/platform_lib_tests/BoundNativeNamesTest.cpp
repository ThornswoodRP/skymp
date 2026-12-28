#include <catch2/catch_all.hpp>

#include "BoundNativeNames.h"

TEST_CASE("A class lookup keeps the native binding order and spelling",
          "[BoundNativeNames]")
{
  BoundNativeNames names;
  names.Add("ObjectReference", "GetName");
  names.Add("ObjectReferenceAlias", "GetAlias");
  names.Add("OBJECTREFERENCE", "IsOpen");
  names.Add("Form", "GetName");
  names.Add("objectreference", "GetName");

  const std::vector<std::string> expected{ "GetName", "IsOpen", "GetName" };
  REQUIRE(names.Get("ObjectReference") == expected);
  REQUIRE(names.Get("objectREFerence") == expected);
  REQUIRE(names.Get("FORM") == std::vector<std::string>{ "GetName" });
  REQUIRE(names.Get("Object").empty());
  REQUIRE(names.Get("WorldSpace").empty());
}

TEST_CASE("Each lookup sees new bindings without changing an earlier snapshot",
          "[BoundNativeNames]")
{
  BoundNativeNames names;
  REQUIRE(names.Get("Game").empty());
  names.Add("Game", "GetPlayer");
  const auto first = names.Get("Game");
  names.Add("game", "GetCameraState");
  names.Add("Utility", "Wait");

  REQUIRE(first == std::vector<std::string>{ "GetPlayer" });
  const std::vector<std::string> expected{ "GetPlayer", "GetCameraState" };
  REQUIRE(names.Get("Game") == expected);
  REQUIRE(names.Get("Utility") == std::vector<std::string>{ "Wait" });
}
