#include "TestUtils.hpp"
#include <catch2/catch_all.hpp>
#include <chrono>

#include "GetBaseActorValues.h"
#include "PacketParser.h"
#include "libespm/Loader.h"

#include "ChangeValuesMessage.h"
#include "SpellCastMessage.h"

PartOne& GetPartOne();
espm::Loader& GetEspmLoader();
extern espm::Loader l;

using namespace std::chrono_literals;

TEST_CASE("An authorized Healing cast survives health reconciliation",
          "[ChangeValues][Restoration][espm]")
{
  PartOne p;
  p.AttachEspm(&GetEspmLoader());
  DoConnect(p, 0);
  const uint32_t actorId = 0xff000ABC;
  p.CreateActor(actorId, { 0, 0, 0 }, 0, 0x3c);
  p.SetUserActor(0, actorId);
  auto& actor = p.worldState.GetFormAt<MpActor>(actorId);
  auto now = std::chrono::system_clock::now();
  p.worldState.SetTimerClock([&] { return now; });
  actor.SetPercentages({ 0.2f, 0.8f, 1.f });
  actor.AddSpell(0x12FCC);
  Equipment eq;
  eq.rightSpell = 0x12FCC;
  actor.SetEquipment(eq);

  RawMessageData raw;
  raw.userId = 0;
  SpellCastMessage cast;
  cast.data.caster = 0x14;
  cast.data.spell = 0x12FCC;
  cast.data.castingSource = 1;
  p.GetActionListener().OnSpellCast(raw, cast);
  now += 1s;
  cast.data.interruptCast = true;
  p.GetActionListener().OnSpellCast(raw, cast);

  actor.SetLastAttributesPercentagesUpdate(std::chrono::steady_clock::now());
  ChangeValuesMessage receipt;
  receipt.data.health = 0.2f + 10.f / actor.GetMaximumValues().health;
  receipt.data.magicka = 0.5f;
  p.GetActionListener().OnChangeValues(raw, receipt);
  CHECK_THAT(actor.GetActorValues().healthPercentage,
             Catch::Matchers::WithinAbs(*receipt.data.health, 0.001f));

  receipt.data.health = 1.f;
  actor.SetLastAttributesPercentagesUpdate(std::chrono::steady_clock::now());
  p.GetActionListener().OnChangeValues(raw, receipt);
  CHECK(actor.GetActorValues().healthPercentage < 0.4f);

  SECTION("Sustained healing gets successive samples before release")
  {
    now += 4s;
    actor.SetPercentages({ 0.2f, 1.f, 1.f });
    cast.data.interruptCast = false;
    p.GetActionListener().OnSpellCast(raw, cast);
    const float maxHealth = actor.GetMaximumValues().health;
    for (int update = 1; update <= 3; ++update) {
      now += 2s;
      receipt.data.health = 0.2f + 20.f * update / maxHealth;
      receipt.data.magicka = 1.f - 0.28f * update;
      actor.SetLastAttributesPercentagesUpdate(std::chrono::steady_clock::now());
      p.GetActionListener().OnChangeValues(raw, receipt);
      CHECK_THAT(actor.GetActorValues().healthPercentage,
                 Catch::Matchers::WithinAbs(*receipt.data.health, 0.001f));
    }
  }

  SECTION("The refused cast and its expiry do not earn healing")
  {
    now += 4s;
    actor.SetPercentages({ 0.2f, 0.8f, 1.f });
    actor.SetGamemodeValueAdds({ { espm::ActorValue::RestorationMod, -1000000.f } });
    cast.data.interruptCast = false;
    p.GetActionListener().OnSpellCast(raw, cast);
    now += 1s;
    receipt.data.health = 0.4f;
    receipt.data.magicka = 0.5f;
    actor.SetLastAttributesPercentagesUpdate(std::chrono::steady_clock::now());
    p.GetActionListener().OnChangeValues(raw, receipt);
    CHECK(actor.GetActorValues().healthPercentage < 0.21f);
  }

  SECTION("A running cast has no extra healing without spent magicka")
  {
    now += 4s;
    actor.SetPercentages({ 0.2f, 0.8f, 1.f });
    cast.data.interruptCast = false;
    p.GetActionListener().OnSpellCast(raw, cast);
    now += 2s;
    receipt.data.health = 0.4f;
    receipt.data.magicka = 0.8f;
    actor.SetLastAttributesPercentagesUpdate(std::chrono::steady_clock::now());
    p.GetActionListener().OnChangeValues(raw, receipt);
    CHECK(actor.GetActorValues().healthPercentage < 0.21f);
  }

  p.worldState.SetTimerClock({});
  p.DestroyActor(actorId);
  DoDisconnect(p, 0);
}

TEST_CASE("Player attribute percentages are changing correctly",
          "[ChangeValues] ")
{
  PartOne& p = GetPartOne();

  DoConnect(p, 0);
  p.CreateActor(0xff000000, { 0, 0, 0 }, 0, 0x3c);
  p.SetUserActor(0, 0xff000000);
  auto& ac = p.worldState.GetFormAt<MpActor>(0xff000000);

  RawMessageData msgData;
  msgData.userId = 0;

  ChangeValuesMessage msg;
  msg.idx = std::nullopt;
  msg.data.health = 0.75f;
  msg.data.magicka = 0.f;
  msg.data.stamina = 0.7f;

  p.GetActionListener().OnChangeValues(msgData, msg);
  auto changeForm = ac.GetChangeForm();

  REQUIRE(changeForm.actorValues.healthPercentage == 0.75f);
  REQUIRE(changeForm.actorValues.magickaPercentage == 0.0f);
  REQUIRE(changeForm.actorValues.staminaPercentage == 0.7f);

  p.DestroyActor(0xff000000);
  DoDisconnect(p, 0);
}

TEST_CASE("OnChangeValues call is cropping percentage values",
          "[ChangeValues]")
{
  PartOne& p = GetPartOne();
  DoConnect(p, 0);
  p.CreateActor(0xff000000, { 0, 0, 0 }, 0, 0x3c);
  p.SetUserActor(0, 0xff000000);
  auto& ac = p.worldState.GetFormAt<MpActor>(0xff000000);

  uint32_t baseId = ac.GetBaseId();
  auto appearance = ac.GetAppearance();
  uint32_t raceId = appearance ? appearance->raceId : 0;
  BaseActorValues baseValues =
    GetBaseActorValues(&p.worldState, baseId, raceId, {});

  RawMessageData msgData;
  msgData.userId = 0;

  ActorValues actorValues;
  actorValues.healthPercentage = 0.1f;
  actorValues.magickaPercentage = 0.f;
  actorValues.staminaPercentage = 0.f;
  ac.SetPercentages(actorValues);
  auto past = std::chrono::steady_clock::now() - 1s;
  ac.SetLastAttributesPercentagesUpdate(past);

  ChangeValuesMessage msg;
  msg.idx = std::nullopt;
  msg.data.health = 1.f;
  msg.data.magicka = 1.f;
  msg.data.stamina = 1.f;
  p.GetActionListener().OnChangeValues(msgData, msg);

  std::chrono::duration<float> elapsedTime =
    std::chrono::steady_clock::now() - past;

  float expectedHealth = baseValues.healRate * baseValues.healRateMult *
    elapsedTime.count() / 10000.0f;
  float expectedMagicka = baseValues.magickaRate * baseValues.magickaRateMult *
    elapsedTime.count() / 10000.0f;
  float expectedStamina = baseValues.staminaRate * baseValues.staminaRateMult *
    elapsedTime.count() / 10000.0f;

  auto changeForm = ac.GetChangeForm();

  REQUIRE_THAT(changeForm.actorValues.healthPercentage,
               Catch::Matchers::WithinAbs(expectedHealth + 0.1f, 0.001f));
  // REQUIRE_THAT(changeForm.actorValues.staminaPercentage,
  //              Catch::Matchers::WithinAbs(expectedStamina, 0.001f));
  REQUIRE_THAT(changeForm.actorValues.magickaPercentage,
               Catch::Matchers::WithinAbs(expectedMagicka, 0.001f));

  p.DestroyActor(0xff000000);
  DoDisconnect(p, 0);
}

TEST_CASE("ChangeValues message is being delivered to client",
          "[ChangeValues]")
{
  PartOne partOne;
  DoConnect(partOne, 0);
  partOne.CreateActor(0xff000000, { 0, 0, 0 }, 0, 0x3c);
  partOne.SetUserActor(0, 0xff000000);
  auto& ac = partOne.worldState.GetFormAt<MpActor>(0xff000000);
  partOne.Messages().clear();

  ChangeValuesMessage msg;
  msg.idx = ac.GetIdx();
  msg.data.health = 1.f;
  msg.data.magicka = 1.f;
  msg.data.stamina = 1.f;

  ac.SendToUser(msg, true);

  REQUIRE(partOne.Messages().size() == 1);
  nlohmann::json message = partOne.Messages()[0].j;
  REQUIRE(message["data"]["health"] == 1.0f);
  REQUIRE(message["data"]["magicka"] == 1.0f);
  REQUIRE(message["data"]["stamina"] == 1.0f);

  partOne.DestroyActor(0xff000000);
  DoDisconnect(partOne, 0);
}

TEST_CASE("OnChangeValues function sends ChangeValues message with new "
          "percentages if input values was incorrect",
          "[ChangeValues]")
{
  using namespace std::chrono_literals;

  PartOne& partOne = GetPartOne();
  DoConnect(partOne, 0);
  partOne.CreateActor(0xff000000, { 0, 0, 0 }, 0, 0x3c);
  partOne.SetUserActor(0, 0xff000000);
  auto& ac = partOne.worldState.GetFormAt<MpActor>(0xff000000);

  nlohmann::json j = nlohmann::json{
    { "t", MsgType::ChangeValues },
    { "data",
      { { "health", 1.0f }, { "magicka", 1.0f }, { "stamina", 1.0f } } }
  };
  ac.SetPercentages({ 0.0f, 0.0f, 0.0f });
  auto past = std::chrono::steady_clock::now() - 1s;
  ac.SetLastAttributesPercentagesUpdate(past);

  partOne.Messages().clear();
  DoMessage(partOne, 0, j);

  REQUIRE(partOne.Messages().size() == 1);
  nlohmann::json message = partOne.Messages()[0].j;

  REQUIRE(message["data"]["health"] != 0.0f);
  REQUIRE(message["data"]["health"] != 1.0f);
  REQUIRE(message["data"]["magicka"] != 0.0f);
  REQUIRE(message["data"]["magicka"] != 1.0f);
  REQUIRE(message["data"]["stamina"] != 0.0f);
  // REQUIRE(message["data"]["stamina"] != 1.0f);

  partOne.DestroyActor(0xff000000);
  DoDisconnect(partOne, 0);
}

TEST_CASE("OnChangeValues function doesn't sends ChangeValues message if "
          "input values is ok",
          "[ChangeValues]")
{
  using namespace std::chrono_literals;

  PartOne& partOne = GetPartOne();
  DoConnect(partOne, 0);
  partOne.CreateActor(0xff000000, { 0, 0, 0 }, 0, 0x3c);
  partOne.SetUserActor(0, 0xff000000);
  auto& ac = partOne.worldState.GetFormAt<MpActor>(0xff000000);
  partOne.Messages().clear();

  nlohmann::json j = nlohmann::json{
    { "t", MsgType::ChangeValues },
    { "data",
      { { "health", 1.0f }, { "magicka", 1.0f }, { "stamina", 1.0f } } }
  };
  ac.SetPercentages({ 1.0f, 1.0f, 1.0f });
  auto past = std::chrono::steady_clock::now() - 1s;
  ac.SetLastAttributesPercentagesUpdate(past);

  DoMessage(partOne, 0, j);

  REQUIRE(partOne.Messages().size() == 0);

  partOne.DestroyActor(0xff000000);
  DoDisconnect(partOne, 0);
}
