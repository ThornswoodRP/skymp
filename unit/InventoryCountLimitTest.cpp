#include "TestUtils.hpp"
#include "WorldState.h"
#include "archives/JsonInputArchive.h"
#include <catch2/catch_all.hpp>
#include <cstdint>
#include <limits>
#include <nlohmann/json.hpp>
#include <stdexcept>
#include <string>

// Thornswood #5819. A pack the gamemode writes (InventoryBinding::Set, which
// is mp.set(id, 'inventory', ...)) was read with nlohmann's get<uint32_t>(),
// a static_cast: a count of 4294967296 became 0 and 4294967300 became 4, and
// the pack was written with it. JsonInputArchive now refuses a number its
// field cannot hold, and Inventory::FromGamemodeJson an entry with no item or
// no count, before anything is written.

namespace {
nlohmann::json PackJson(const nlohmann::json& count)
{
  return nlohmann::json{
    { "entries",
      nlohmann::json::array({ { { "baseId", 0xf }, { "count", count } } }) }
  };
}

nlohmann::json Count(const std::string& text)
{
  return nlohmann::json::parse(text);
}
}

TEST_CASE("A count is read only when it is a whole number a count holds",
          "[Inventory][InventoryCountLimit]")
{
  for (const auto* text :
       { "4294967296", "4294967300", "18446744073709551615",
         "99999999999999999999999", "-1", "-4294967295", "2.5", "4294967296.0",
         "1e10", "-0.5", "\"4\"", "true", "null", "[4]", "{}" }) {
    CAPTURE(text);
    REQUIRE_THROWS_AS(Inventory::FromJson(PackJson(Count(text))),
                      std::runtime_error);
  }

  REQUIRE(
    Inventory::FromJson(PackJson(Count("4294967295"))).entries.at(0).count ==
    std::numeric_limits<uint32_t>::max());
  REQUIRE(Inventory::FromJson(PackJson(Count("0"))).entries.at(0).count == 0);
  // A whole number written as a float is the same number.
  REQUIRE(Inventory::FromJson(PackJson(Count("4.0"))).entries.at(0).count ==
          4);
  REQUIRE(
    Inventory::FromJson(PackJson(Count("4294967295.0"))).entries.at(0).count ==
    std::numeric_limits<uint32_t>::max());
}

TEST_CASE("Every number of an entry is read only when its field holds it",
          "[Inventory][InventoryCountLimit]")
{
  auto entryWith = [](const char* key, const nlohmann::json& value) {
    auto entry = nlohmann::json{ { "baseId", 0xf }, { "count", 1 } };
    entry[key] = value;
    return nlohmann::json{ { "entries", nlohmann::json::array({ entry }) } };
  };
  REQUIRE_THROWS(Inventory::FromJson(entryWith("baseId", 4294967296)));
  REQUIRE_THROWS(Inventory::FromJson(entryWith("baseId", -1)));
  REQUIRE_THROWS(Inventory::FromJson(entryWith("soul", 256)));
  REQUIRE_THROWS(Inventory::FromJson(entryWith("poisonCount", -1)));
  REQUIRE_THROWS(Inventory::FromJson(entryWith("health", 1e39)));
  REQUIRE_THROWS(Inventory::FromJson(entryWith("worn", 1)));
  REQUIRE(Inventory::FromJson(entryWith("soul", 255)).entries.at(0).soul ==
          255);
  REQUIRE(Inventory::FromJson(entryWith("health", 1.5)).entries.at(0).health ==
          1.5f);

  // A list is read only from an array: nlohmann iterates a number as a list
  // of that one number.
  REQUIRE_THROWS(Inventory::FromJson(nlohmann::json{ { "entries", 4 } }));
  REQUIRE_THROWS(Inventory::FromJson(
    nlohmann::json{ { "entries", nlohmann::json::object() } }));
}

TEST_CASE("A pack the gamemode writes names an item and holds at least one",
          "[Inventory][InventoryCountLimit]")
{
  REQUIRE_THROWS(Inventory::FromGamemodeJson(PackJson(0)));
  REQUIRE_THROWS(Inventory::FromGamemodeJson(PackJson(4294967296)));
  REQUIRE_THROWS(Inventory::FromGamemodeJson(nlohmann::json{
    { "entries",
      nlohmann::json::array({ { { "baseId", 0 }, { "count", 1 } } }) } }));

  const auto most = Inventory::FromGamemodeJson(PackJson(4294967295));
  REQUIRE(most.entries.size() == 1);
  REQUIRE(most.entries[0].count == std::numeric_limits<uint32_t>::max());
  REQUIRE(Inventory::FromGamemodeJson(PackJson(1)).entries[0].count == 1);
  REQUIRE(Inventory::FromGamemodeJson(
            nlohmann::json{ { "entries", nlohmann::json::array() } })
            .entries.empty());
}

TEST_CASE("A pack set with a count of 4294967296 is refused and unchanged",
          "[Inventory][InventoryCountLimit][espm]")
{
  PartOne server;
  AttachSkyrimFiles(server);
  constexpr uint32_t id = 0xff000abc;
  server.worldState.AddForm(
    std::make_unique<MpActor>(
      LocationalData{ { 1, 1, 1 }, {}, FormDesc::Tamriel() },
      server.CreateFormCallbacks(), 0x7),
    id);
  auto& actor = server.worldState.GetFormAt<MpActor>(id);

  Inventory pack;
  pack.entries.emplace_back(0xf, 100);
  pack.entries.emplace_back(0x12eb7, 1);
  actor.SetInventory(pack);
  const auto before = actor.GetInventory().ToJson();

  // What InventoryBinding::Set does with the value the gamemode hands it.
  auto set = [&](const nlohmann::json& j) {
    actor.SetInventory(Inventory::FromGamemodeJson(j));
  };

  auto wrapped = PackJson(4294967296);
  wrapped["entries"].push_back({ { "baseId", 0x12eb7 }, { "count", 1 } });
  REQUIRE_THROWS_AS(set(wrapped), std::runtime_error);
  REQUIRE(actor.GetInventory().ToJson() == before);

  REQUIRE_THROWS_AS(set(PackJson(4294967300)), std::runtime_error);
  REQUIRE_THROWS_AS(set(PackJson(-1)), std::runtime_error);
  REQUIRE_THROWS_AS(set(PackJson(2.5)), std::runtime_error);
  REQUIRE_THROWS_AS(set(PackJson(0)), std::runtime_error);
  REQUIRE(actor.GetInventory().ToJson() == before);

  set(PackJson(4294967295));
  REQUIRE(actor.GetInventory().entries.size() == 1);
  REQUIRE(actor.GetInventory().entries[0].count ==
          std::numeric_limits<uint32_t>::max());
}
