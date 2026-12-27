#include "TestUtils.hpp"
#include <algorithm>

#include "MsgType.h"

using Catch::Matchers::ContainsSubstring;

TEST_CASE("SetRaceMenuOpen failures", "[PartOne]")
{

  PartOne partOne;

  partOne.CreateActor(0xff000000, { 1.f, 2.f, 3.f }, 180.f, 0x3c);

  REQUIRE(partOne.worldState.GetFormAt<MpObjectReference>(0xff000000)
            .GetChangeForm()
            .isRaceMenuOpen == false);

  partOne.SetRaceMenuOpen(0xff000000, true);
  // sets the flag; with no owner yet there is nobody to tell, and the first
  // packet an owner gets carries it (Thornswood #1560)
  REQUIRE(partOne.worldState.GetFormAt<MpObjectReference>(0xff000000)
            .GetChangeForm()
            .isRaceMenuOpen == true);

  REQUIRE_THROWS_WITH(
    partOne.SetRaceMenuOpen(0xffffffff, true),
    ContainsSubstring("Form with id 0xffffffff doesn't exist"));

  partOne.worldState.AddForm(std::make_unique<MpForm>(), 0xffffffff);

  REQUIRE_THROWS_WITH(
    partOne.SetRaceMenuOpen(0xffffffff, true),
    ContainsSubstring("Form with id 0xffffffff is not Actor"));
}

TEST_CASE("SetRaceMenuOpen", "[PartOne]")
{

  PartOne partOne;

  DoConnect(partOne, 1);
  partOne.CreateActor(0xff000000, { 1.f, 2.f, 3.f }, 180.f, 0x3c);
  auto actor = std::dynamic_pointer_cast<MpActor>(
    partOne.worldState.LookupFormById(0xff000000));
  partOne.SetUserActor(1, 0xff000000);
  partOne.Messages().clear();

  REQUIRE(actor->IsRaceMenuOpen() == false);

  partOne.SetRaceMenuOpen(0xff000000, true);

  REQUIRE(actor->IsRaceMenuOpen() == true);
  REQUIRE(partOne.Messages().size() == 1);
  REQUIRE(
    partOne.Messages()[0].j ==
    nlohmann::json{ { "t", MsgType::SetRaceMenuOpen }, { "open", true } });
  REQUIRE(partOne.Messages()[0].userId == 1);
  REQUIRE(partOne.Messages()[0].reliable);

  for (int i = 0; i < 3; ++i)
    partOne.SetRaceMenuOpen(0xff000000, true);
  REQUIRE(partOne.Messages().size() == 1);

  partOne.SetRaceMenuOpen(0xff000000, false);
  REQUIRE(partOne.Messages().size() == 2);
  REQUIRE(
    partOne.Messages()[1].j ==
    nlohmann::json{ { "t", MsgType::SetRaceMenuOpen }, { "open", false } });
  REQUIRE(partOne.Messages()[1].userId == 1);
  REQUIRE(partOne.Messages()[1].reliable);

  for (int i = 0; i < 3; ++i)
    partOne.SetRaceMenuOpen(0xff000000, false);
  REQUIRE(partOne.Messages().size() == 2);
}

TEST_CASE("Appearance <=> JSON casts", "[PartOne]")
{
  simdjson::dom::parser p;
  auto jAppearanceSimd = p.parse(jAppearance["data"].dump());
  auto appearance = Appearance::FromJson(jAppearanceSimd.value());

  REQUIRE(nlohmann::json::parse(appearance.ToJson()) == jAppearance["data"]);
}

// Thornswood #10405: RaceMenu's own face sliders travel, are kept and come
// back, and a face saved without any still loads.
TEST_CASE("Appearance keeps RaceMenu's face shapes", "[PartOne]")
{
  auto j = jAppearance["data"];
  REQUIRE(!Appearance::FromJson(j).faceShapes.has_value());

  j["faceShapes"] = { { { "name", "CME_JawForward" }, { "value", 0.25 } },
                      { { "name", "ECE_NoseSize" }, { "value", -1.0 } } };
  const auto appearance = Appearance::FromJson(j);
  REQUIRE(appearance.faceShapes->size() == 2);
  REQUIRE(nlohmann::json::parse(appearance.ToJson()) == j);

  simdjson::dom::parser p;
  auto jSimd = p.parse(j.dump());
  REQUIRE(Appearance::FromJson(jSimd.value()) == appearance);
}

TEST_CASE("UpdateAppearance stores and forwards RaceMenu's face shapes",
          "[PartOne]")
{
  PartOne partOne;
  DoConnect(partOne, 0);
  partOne.CreateActor(0xff000ABC, { 1.f, 2.f, 3.f }, 180.f, 0x3c);
  partOne.SetUserActor(0, 0xff000ABC);
  partOne.SetRaceMenuOpen(0xff000ABC, true);
  DoConnect(partOne, 1);
  partOne.CreateActor(0xffABCABC, { 11.f, 22.f, 33.f }, 180.f, 0x3c);
  partOne.SetUserActor(1, 0xffABCABC);
  partOne.Messages().clear();

  auto sent = jAppearance;
  sent["data"]["faceShapes"] = { { { "name", "CME_JawForward" },
                                   { "value", 0.25 } } };
  DoMessage(partOne, 0, sent);

  REQUIRE(std::count_if(partOne.Messages().begin(), partOne.Messages().end(),
                        [&](auto m) {
                          return m.j["t"] == MsgType::UpdateAppearance &&
                            m.userId == 1 && m.j["data"] == sent["data"];
                        }) == 1);
  auto& ac = partOne.worldState.GetFormAt<MpActor>(0xff000ABC);
  REQUIRE(nlohmann::json::parse(ac.GetAppearanceAsJson()) == sent["data"]);
}

TEST_CASE("UpdateAppearance1", "[PartOne]")
{

  PartOne partOne;

  DoConnect(partOne, 0);
  partOne.CreateActor(0xff000ABC, { 1.f, 2.f, 3.f }, 180.f, 0x3c);
  partOne.SetUserActor(0, 0xff000ABC);
  partOne.SetRaceMenuOpen(0xff000ABC, true);

  DoConnect(partOne, 1);
  partOne.CreateActor(0xffABCABC, { 11.f, 22.f, 33.f }, 180.f, 0x3c);
  partOne.SetUserActor(1, 0xffABCABC);

  partOne.Messages().clear();
  auto doAppearance = [&] { DoMessage(partOne, 0, jAppearance); };
  doAppearance();

  // Player 0 is hidden until a face is stored, so the CreateActor is expected.
  REQUIRE(partOne.Messages().size() == 3);
  REQUIRE(std::count_if(partOne.Messages().begin(), partOne.Messages().end(),
                        [&](auto m) {
                          return m.j["t"] == MsgType::CreateActor &&
                            m.j["idx"] == 0 && m.reliable && m.userId == 1 &&
                            m.j["appearance"] == jAppearance["data"];
                        }) == 1);
  REQUIRE(std::count_if(partOne.Messages().begin(), partOne.Messages().end(),
                        [&](auto m) {
                          return m.j["t"] == MsgType::UpdateAppearance &&
                            m.j["idx"] == 0 && m.reliable && m.userId == 1 &&
                            m.j["data"] == jAppearance["data"];
                        }) == 1);
  REQUIRE(std::count_if(partOne.Messages().begin(), partOne.Messages().end(),
                        [&](auto m) {
                          return m.j["t"] == MsgType::UpdateAppearance &&
                            m.j["idx"] == 0 && m.reliable && m.userId == 0 &&
                            m.j["data"] == jAppearance["data"];
                        }) == 1);

  auto& ac = partOne.worldState.GetFormAt<MpActor>(0xff000ABC);
  REQUIRE(ac.GetAppearance() != nullptr);
  REQUIRE(nlohmann::json::parse(ac.GetAppearanceAsJson()) ==
          jAppearance["data"]);
  REQUIRE(ac.IsRaceMenuOpen() == false);
}

TEST_CASE("UpdateAppearance2", "[PartOne]")
{

  PartOne partOne;

  DoConnect(partOne, 0);
  partOne.CreateActor(0xff000ABC, { 1.f, 2.f, 3.f }, 180.f, 0x3c);
  partOne.SetUserActor(0, 0xff000ABC);
  partOne.SetRaceMenuOpen(0xff000ABC, true);

  DoConnect(partOne, 1);
  partOne.CreateActor(0xffABCABC, { 11.f, 22.f, 33.f }, 180.f, 0x3c);
  partOne.SetUserActor(1, 0xffABCABC);

  partOne.Messages().clear();
  auto doAppearance = [&] { DoMessage(partOne, 0, jAppearance); };
  doAppearance();

  // Player 0 is hidden until a face is stored, so the CreateActor is expected.
  REQUIRE(partOne.Messages().size() == 3);
  REQUIRE(std::count_if(partOne.Messages().begin(), partOne.Messages().end(),
                        [&](auto m) {
                          return m.j["t"] == MsgType::CreateActor &&
                            m.j["idx"] == 0 && m.reliable && m.userId == 1 &&
                            m.j["appearance"] == jAppearance["data"];
                        }) == 1);
  REQUIRE(std::count_if(partOne.Messages().begin(), partOne.Messages().end(),
                        [&](auto m) {
                          return m.j["t"] == MsgType::UpdateAppearance &&
                            m.j["idx"] == 0 && m.reliable && m.userId == 1 &&
                            m.j["data"] == jAppearance["data"];
                        }) == 1);
  REQUIRE(std::count_if(partOne.Messages().begin(), partOne.Messages().end(),
                        [&](auto m) {
                          return m.j["t"] == MsgType::UpdateAppearance &&
                            m.j["idx"] == 0 && m.reliable && m.userId == 0 &&
                            m.j["data"] == jAppearance["data"];
                        }) == 1);

  REQUIRE(partOne.worldState.GetFormAt<MpActor>(0xff000ABC).GetAppearance() !=
          nullptr);
  REQUIRE(
    nlohmann::json::parse(partOne.worldState.GetFormAt<MpActor>(0xff000ABC)
                            .GetAppearanceAsJson()) == jAppearance["data"]);
}

TEST_CASE("A weight of 300 never reaches a neighbour", "[PartOne]")
{
  // Thornswood #1005: the engine forwards the parsed and checked appearance,
  // not the client's raw bytes.
  PartOne partOne;

  DoConnect(partOne, 0);
  partOne.CreateActor(0xff000ABC, { 1.f, 2.f, 3.f }, 180.f, 0x3c);
  partOne.SetUserActor(0, 0xff000ABC);
  partOne.SetRaceMenuOpen(0xff000ABC, true);

  DoConnect(partOne, 1);
  partOne.CreateActor(0xffABCABC, { 11.f, 22.f, 33.f }, 180.f, 0x3c);
  partOne.SetUserActor(1, 0xffABCABC);

  partOne.Messages().clear();
  auto sent = jAppearance;
  sent["data"]["weight"] = 300;
  sent["data"]["notAnAppearanceField"] = "carried by the raw bytes";
  DoMessage(partOne, 0, sent);

  auto expected = jAppearance["data"];
  expected["weight"] = 100;

  int forwarded = 0;
  for (auto& m : partOne.Messages()) {
    if (m.j["t"] == MsgType::UpdateAppearance) {
      REQUIRE(m.j["idx"] == 0);
      REQUIRE(m.j["data"]["weight"] == 100);
      REQUIRE(!m.j["data"].contains("notAnAppearanceField"));
      REQUIRE(m.j["data"] == expected);
      ++forwarded;
    }
    if (m.j["t"] == MsgType::CreateActor && m.j.contains("appearance")) {
      REQUIRE(m.j["appearance"]["weight"] == 100);
    }
  }
  // the neighbour (user 1) and the sender's own echo (user 0)
  REQUIRE(forwarded == 2);

  auto& ac = partOne.worldState.GetFormAt<MpActor>(0xff000ABC);
  REQUIRE(ac.GetAppearance() != nullptr);
  REQUIRE(ac.GetAppearance()->weight == 100.f);
}

TEST_CASE("An appearance update must name a race in the loaded world",
          "[PartOne][espm]")
{
  extern PartOne& GetPartOne();
  auto& partOne = GetPartOne();
  constexpr uint32_t id = 0xff000abc;
  DoConnect(partOne, 0);
  partOne.CreateActor(id, { 1.f, 2.f, 3.f }, 180.f, 0x3c);
  partOne.SetUserActor(0, id);
  auto& actor = partOne.worldState.GetFormAt<MpActor>(id);
  auto sent = jAppearance;
  sent["idx"] = actor.GetIdx();
  sent["data"]["raceId"] = 0x040099b8;
  partOne.SetRaceMenuOpen(id, true);
  DoMessage(partOne, 0, sent);
  REQUIRE_FALSE(actor.HasStoredAppearance());
  REQUIRE(actor.IsRaceMenuOpen());

  sent["data"]["raceId"] = 0x13746; // NordRace
  DoMessage(partOne, 0, sent);
  REQUIRE(actor.HasStoredAppearance());
  REQUIRE(actor.GetRaceId() == 0x13746);
  REQUIRE_FALSE(actor.IsRaceMenuOpen());
}

TEST_CASE("A negative appearance weight is held to 0", "[PartOne]")
{
  PartOne partOne;

  DoConnect(partOne, 0);
  partOne.CreateActor(0xff000ABC, { 1.f, 2.f, 3.f }, 180.f, 0x3c);
  partOne.SetUserActor(0, 0xff000ABC);
  partOne.SetRaceMenuOpen(0xff000ABC, true);

  DoConnect(partOne, 1);
  partOne.CreateActor(0xffABCABC, { 11.f, 22.f, 33.f }, 180.f, 0x3c);
  partOne.SetUserActor(1, 0xffABCABC);

  partOne.Messages().clear();
  auto sent = jAppearance;
  sent["data"]["weight"] = -50;
  DoMessage(partOne, 0, sent);

  for (auto& m : partOne.Messages()) {
    if (m.j["t"] == MsgType::UpdateAppearance) {
      REQUIRE(m.j["data"]["weight"] == 0);
    }
  }
  REQUIRE(partOne.worldState.GetFormAt<MpActor>(0xff000ABC)
            .GetAppearance()
            ->weight == 0.f);
}
