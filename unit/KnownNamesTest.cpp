#include "TestUtils.hpp"
#include "CreateActorMessage.h"
#include "UpdateAppearanceMessage.h"

// THORNSWOOD (Thornswood #7476). Whose name each person's game is told: see
// KnownNames.h.

namespace {
constexpr uint32_t kOberyn = 0xff000ABC;
constexpr uint32_t kOther = 0xff000FFF;

// User 0 plays Oberyn (profile 1), already in the world; user 1 (profile 2)
// joins beside him, so user 1's game streams Oberyn in.
void TwoPeople(PartOne& partOne, bool onlyKnown)
{
  partOne.GetActionListener();
  partOne.knownNames.SetOnlyKnown(onlyKnown);

  DoConnect(partOne, 0);
  partOne.CreateActor(kOberyn, { 1.f, 2.f, 3.f }, 180.f, 0x3c, 1);
  partOne.SetUserActor(0, kOberyn);
  const Appearance appearance = Appearance::FromJson(jAppearance["data"]);
  partOne.worldState.GetFormAt<MpActor>(kOberyn).SetAppearance(&appearance);
  partOne.Messages().clear();

  DoConnect(partOne, 1);
  partOne.CreateActor(kOther, { 100.f, 200.f, 300.f }, 180.f, 0x3c, 2);
  partOne.SetUserActor(1, kOther);
}

std::vector<std::string> NamesSentTo(PartOne& partOne,
                                     Networking::UserId userId)
{
  std::vector<std::string> names;
  const auto idx = partOne.worldState.GetFormAt<MpActor>(kOberyn).GetIdx();
  for (auto& m : partOne.Messages()) {
    if (m.userId != userId) {
      continue;
    }
    if (auto create = dynamic_cast<CreateActorMessage*>(m.message.get())) {
      if (create->idx == idx && create->appearance) {
        names.push_back(create->appearance->name);
      }
    }
    if (auto update =
          dynamic_cast<UpdateAppearanceMessage*>(m.message.get())) {
      if (update->idx == idx && update->data) {
        names.push_back(update->data->name);
      }
    }
  }
  return names;
}
}

TEST_CASE("KnownNames: off, every game is told the real name", "[KnownNames]")
{
  PartOne partOne;
  TwoPeople(partOne, false);
  REQUIRE(NamesSentTo(partOne, 1) == std::vector<std::string>{ "Oberyn" });
}

TEST_CASE("KnownNames: a stranger's game is told Stranger", "[KnownNames]")
{
  PartOne partOne;
  TwoPeople(partOne, true);
  REQUIRE(NamesSentTo(partOne, 1) == std::vector<std::string>{ "Stranger" });
}

TEST_CASE("KnownNames: a friend's game is told the name where they stand",
          "[KnownNames]")
{
  PartOne partOne;
  TwoPeople(partOne, true);
  partOne.Messages().clear();

  partOne.knownNames.SetKnown(partOne.worldState, kOther, { kOberyn });
  REQUIRE(NamesSentTo(partOne, 1) == std::vector<std::string>{ "Oberyn" });

  // The same set again changes nothing, so nothing is sent.
  partOne.Messages().clear();
  partOne.knownNames.SetKnown(partOne.worldState, kOther, { kOberyn });
  REQUIRE(NamesSentTo(partOne, 1).empty());

  // Taken off the list: Stranger again, at once.
  partOne.knownNames.SetKnown(partOne.worldState, kOther, {});
  REQUIRE(NamesSentTo(partOne, 1) == std::vector<std::string>{ "Stranger" });
}

TEST_CASE("KnownNames: a known name is told when they stream in",
          "[KnownNames]")
{
  PartOne partOne;
  partOne.GetActionListener();
  partOne.knownNames.SetOnlyKnown(true);
  partOne.knownNames.SetKnown(partOne.worldState, kOther, { kOberyn });

  DoConnect(partOne, 0);
  partOne.CreateActor(kOberyn, { 1.f, 2.f, 3.f }, 180.f, 0x3c, 1);
  partOne.SetUserActor(0, kOberyn);
  const Appearance appearance = Appearance::FromJson(jAppearance["data"]);
  partOne.worldState.GetFormAt<MpActor>(kOberyn).SetAppearance(&appearance);
  partOne.Messages().clear();

  DoConnect(partOne, 1);
  partOne.CreateActor(kOther, { 100.f, 200.f, 300.f }, 180.f, 0x3c, 2);
  partOne.SetUserActor(1, kOther);
  REQUIRE(NamesSentTo(partOne, 1) == std::vector<std::string>{ "Oberyn" });
}

TEST_CASE("KnownNames: an actor with no profile keeps its name",
          "[KnownNames]")
{
  PartOne partOne;
  partOne.knownNames.SetOnlyKnown(true);
  partOne.CreateActor(kOberyn, { 1.f, 2.f, 3.f }, 180.f, 0x3c);
  partOne.CreateActor(kOther, { 100.f, 200.f, 300.f }, 180.f, 0x3c, 2);
  auto& npc = partOne.worldState.GetFormAt<MpActor>(kOberyn);
  auto& listener = partOne.worldState.GetFormAt<MpActor>(kOther);
  REQUIRE(partOne.knownNames.Knows(npc, listener));

  // And everybody knows themselves.
  REQUIRE(partOne.knownNames.Knows(listener, listener));
}
