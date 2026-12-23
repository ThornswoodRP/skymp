#include "TestUtils.hpp"

#include "MpChangeForms.h"
#include "MpObjectReference.h"

extern espm::Loader& GetEspmLoader();

/*
  THORNSWOOD (Thornswood #8157). A session property is a value for the game of
  the person on an actor while they are on it. The gamemode builds such values
  from what is live, such as the journal pages other people share with them,
  and a copy saved on the character outlived the sharing: an unshare, an
  unfriend or a deletion request while the person was offline left it there.
*/

namespace {
constexpr uint32_t kFirst = 0xff000abc;
constexpr uint32_t kSecond = 0xff000abd;
const std::string kShared = "{\"pages\":[\"a friend's page\"]}";

size_t PropertyMessagesTo(PartOne& partOne, Networking::UserId userId,
                          const std::string& propName)
{
  size_t n = 0;
  for (auto& m : partOne.Messages()) {
    if (m.userId == userId && m.j.contains("propName") &&
        m.j["propName"] == propName) {
      ++n;
    }
  }
  return n;
}

bool Visited(MpObjectReference& refr, const std::string& propName,
             const std::string& valueDump)
{
  CreateActorMessage message;
  refr.VisitProperties(message, VisitPropertiesMode::All);
  for (auto& entry : message.customPropsJsonDumps) {
    if (entry.propName == propName && entry.propValueJsonDump == valueDump) {
      return true;
    }
  }
  return false;
}
}

TEST_CASE("A session property is sent but never saved",
          "[SessionProperties][8157][espm]")
{
  PartOne partOne;
  partOne.AttachEspm(&GetEspmLoader());
  DoConnect(partOne, 0);
  partOne.CreateActor(kFirst, { 1.f, 2.f, 3.f }, 180.f, 0x3c);
  partOne.SetUserActor(0, kFirst);
  auto& actor = partOne.worldState.GetFormAt<MpActor>(kFirst);

  partOne.Messages().clear();
  actor.SetSessionPropertyValueDump("thornswoodTest", kShared, true, false);
  REQUIRE(PropertyMessagesTo(partOne, 0, "thornswoodTest") == 1);
  REQUIRE(actor.GetSessionPropertyValueDump("thornswoodTest") == kShared);

  // The same value again tells nobody, as for a saved property (#6247).
  partOne.Messages().clear();
  actor.SetSessionPropertyValueDump("thornswoodTest", kShared, true, false);
  REQUIRE(partOne.Messages().empty());

  // Not in the change form, which is what the save writes.
  REQUIRE(actor.GetDynamicFields().GetValueDump("thornswoodTest") == "null");
  REQUIRE(actor.GetChangeForm().dynamicFields.GetValueDump("thornswoodTest") ==
          "null");
  REQUIRE(DumpChangeForm(ThroughSave(actor.GetChangeForm()))
            .find("a friend's page") == std::string::npos);

  // But it goes with the actor's other properties when the actor is sent.
  REQUIRE(Visited(actor, "thornswoodTest", kShared));
}

TEST_CASE("A session property is forgotten when its person disconnects",
          "[SessionProperties][8157][espm]")
{
  PartOne partOne;
  partOne.AttachEspm(&GetEspmLoader());
  DoConnect(partOne, 0);
  partOne.CreateActor(kFirst, { 1.f, 2.f, 3.f }, 180.f, 0x3c);
  partOne.SetUserActor(0, kFirst);
  auto& actor = partOne.worldState.GetFormAt<MpActor>(kFirst);
  actor.SetSessionPropertyValueDump("thornswoodTest", kShared, true, false);

  // The gamemode's disconnect event still reads it.
  struct Listener : FakeListener
  {
    MpActor* actor = nullptr;
    std::string seen;
    void OnDisconnect(Networking::UserId) override
    {
      seen = actor->GetSessionPropertyValueDump("thornswoodTest");
    }
  };
  auto listener = std::make_shared<Listener>();
  listener->actor = &actor;
  partOne.AddListener(listener);

  DoDisconnect(partOne, 0);
  REQUIRE(listener->seen == kShared);
  REQUIRE(actor.GetSessionPropertyValueDump("thornswoodTest") == "null");
  REQUIRE(!Visited(actor, "thornswoodTest", kShared));

  // Back on the same character, nothing of the last session is sent.
  DoConnect(partOne, 1);
  partOne.SetUserActor(1, kFirst);
  REQUIRE(!Visited(actor, "thornswoodTest", kShared));
}

TEST_CASE("A session property is forgotten when its person moves to another "
          "actor or to none",
          "[SessionProperties][8157][espm]")
{
  PartOne partOne;
  partOne.AttachEspm(&GetEspmLoader());
  DoConnect(partOne, 0);
  partOne.CreateActor(kFirst, { 1.f, 2.f, 3.f }, 180.f, 0x3c);
  partOne.CreateActor(kSecond, { 1.f, 2.f, 3.f }, 180.f, 0x3c);
  partOne.SetUserActor(0, kFirst);
  auto& first = partOne.worldState.GetFormAt<MpActor>(kFirst);
  auto& second = partOne.worldState.GetFormAt<MpActor>(kSecond);

  first.SetSessionPropertyValueDump("thornswoodTest", kShared, true, false);
  // Attached to the actor it is already on: the session goes on.
  partOne.SetUserActor(0, kFirst);
  REQUIRE(first.GetSessionPropertyValueDump("thornswoodTest") == kShared);

  // Another character.
  partOne.SetUserActor(0, kSecond);
  REQUIRE(first.GetSessionPropertyValueDump("thornswoodTest") == "null");

  // None.
  second.SetSessionPropertyValueDump("thornswoodTest", kShared, true, false);
  partOne.SetUserActor(0, 0);
  REQUIRE(second.GetSessionPropertyValueDump("thornswoodTest") == "null");
}

TEST_CASE("A session property can only be set on an actor",
          "[SessionProperties][8157]")
{
  MpObjectReference refr(LocationalData(), FormCallbacks::DoNothing(),
                         0xDEADBEEF, "STAT");
  REQUIRE_THROWS(
    refr.SetSessionPropertyValueDump("thornswoodTest", "1", true, false));
}

// ONE SHOT, 23 Dec 2026, deleted in the next release with
// PartOne::ForgetSavedValuesOf.
TEST_CASE("A copy saved before a name became a session property is taken "
          "out of every character",
          "[SessionProperties][8157][espm]")
{
  PartOne partOne;
  partOne.AttachEspm(&GetEspmLoader());
  partOne.CreateActor(kFirst, { 1.f, 2.f, 3.f }, 180.f, 0x3c, 7);
  partOne.CreateActor(kSecond, { 1.f, 2.f, 3.f }, 180.f, 0x3c, 8);
  auto& first = partOne.worldState.GetFormAt<MpActor>(kFirst);
  auto& second = partOne.worldState.GetFormAt<MpActor>(kSecond);

  // As the gamemode saved it before #8157: in the change form.
  first.SetPropertyValueDump("thornswoodTest", kShared, true, false);
  first.SetPropertyValueDump("thornswoodKept", "1", true, false);
  second.SetPropertyValueDump("thornswoodKept", "2", true, false);
  REQUIRE(DumpChangeForm(ThroughSave(first.GetChangeForm()))
            .find("a friend's page") != std::string::npos);

  REQUIRE(partOne.ForgetSavedValuesOf("thornswoodTest") == 1);

  REQUIRE(first.GetChangeForm().dynamicFields.GetValueDump(
            "thornswoodTest") == "null");
  REQUIRE(DumpChangeForm(ThroughSave(first.GetChangeForm()))
            .find("a friend's page") == std::string::npos);
  REQUIRE(!Visited(first, "thornswoodTest", kShared));
  // The character's other saved values stay as they were.
  REQUIRE(first.GetChangeForm().dynamicFields.GetValueDump(
            "thornswoodKept") == "1");
  REQUIRE(second.GetChangeForm().dynamicFields.GetValueDump(
            "thornswoodKept") == "2");

  // The next start finds nothing to take out.
  REQUIRE(partOne.ForgetSavedValuesOf("thornswoodTest") == 0);
}
