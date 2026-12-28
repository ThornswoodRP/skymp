#include "TestUtils.hpp"
#include "libespm/GroupUtils.h"
#include "libespm/Loader.h"
#include <catch2/catch_all.hpp>

#include "GetBaseActorValues.h"

extern espm::Loader l;
PartOne& GetPartOne();
espm::Loader& GetEspmLoader();

TEST_CASE("GetBaseActorValues works correctly", "[GetBaseActorValues]")
{
  // Ri'saad is a Khajiit roving merchant from caravan.
  const uint32_t kRisaadFormId = 0x0001B1DB;

  PartOne& p = GetPartOne();
  DoConnect(p, 0);
  p.CreateActor(kRisaadFormId, { 0, 0, 0 }, 0, 0x3c);
  p.SetUserActor(0, kRisaadFormId);
  auto& ac = p.worldState.GetFormAt<MpActor>(kRisaadFormId);

  uint32_t baseId = ac.GetBaseId();
  auto appearance = ac.GetAppearance();
  uint32_t raceId = appearance ? appearance->raceId : 0;
  BaseActorValues baseValues =
    GetBaseActorValues(&p.worldState, baseId, raceId, {});

  REQUIRE(baseValues.health == 100.f);
  REQUIRE(baseValues.stamina == 100.f);
  REQUIRE(baseValues.magicka == 100.f);
  REQUIRE(baseValues.healRate == 0.7f);
  REQUIRE(baseValues.staminaRate == 5.f);
  REQUIRE(baseValues.magickaRate == 3.f);
}

TEST_CASE("Player base overrides are realm scoped, partial and reversible",
          "[GetBaseActorValues][espm]")
{
  using AV = espm::ActorValue;
  PartOne world;
  world.AttachEspm(&GetEspmLoader());
  auto& w = world.worldState;
  constexpr uint32_t nord = 0x13746;
  constexpr uint32_t khajiit = 0x13745;
  REQUIRE(w.IsPlayableRace(nord));
  REQUIRE(w.IsPlayableRace(khajiit));
  REQUIRE_FALSE(w.IsPlayableRace(0x7));
  const auto original = GetBaseActorValues(&w, 0x7, nord, {}, false);
  constexpr uint32_t npc = 0x1b1db;
  const auto npcBefore = GetBaseActorValues(&w, npc, khajiit, {});
  const auto records = w.GetEspm().GetBrowser().GetDistinctRecordsByType("RACE");
  CHECK(records.size() >= 10);

  const auto actorId = world.CreateActor(0xff0007ab, {0, 0, 0}, 0, 0x3c);
  auto& actor = w.GetFormAt<MpActor>(actorId);
  Appearance face;
  face.raceId = nord;
  actor.SetAppearance(&face);
  actor.SetPercentages({0.25f, 0.5f, 0.75f});
  w.ReplacePlayerBaseOverrides({{0, {{AV::Health, 180.f}, {AV::HealRate, 0.f}}},
                                {nord, {{AV::Health, 220.f}, {AV::StaminaRate, 6.f}}}});
  CHECK(actor.GetMaximumValues().health == 220.f);
  CHECK(actor.GetActorValues().healRate == 0.f);
  CHECK(actor.GetActorValues().staminaRate == 6.f);
  CHECK(actor.GetActorValues().healthPercentage == 0.25f);
  CHECK(actor.GetActorValues().magickaPercentage == 0.5f);
  CHECK(actor.GetActorValues().staminaPercentage == 0.75f);
  actor.SetGamemodeValueAdds({{AV::Health, 10.f}, {AV::Stamina, 12.f}});
  CHECK(actor.GetMaximumValues().health == 230.f);
  CHECK(actor.GetMaximumValues().stamina == original.stamina + 12.f);
  actor.SetGamemodeValueAdds({});
  CHECK(GetBaseActorValues(&w, 0x7, khajiit, {}).health == 180.f);
  CHECK(GetBaseActorValues(&w, 0x7, nord, {}, false).ToTuple() == original.ToTuple());
  CHECK(GetBaseActorValues(&w, npc, khajiit, {}).ToTuple() == npcBefore.ToTuple());

  REQUIRE_THROWS(w.ReplacePlayerBaseOverrides({{0, {{AV::Health, 50.f}}},
                                                {nord, {{AV::HealRate, -0.1f}}}}));
  REQUIRE_THROWS(w.ReplacePlayerBaseOverrides({{0x7, {{AV::Health, 50.f}}}}));
  REQUIRE_THROWS(w.ReplacePlayerBaseOverrides({{0, {{AV::CarryWeight, -50.f}}}}));
  REQUIRE_THROWS(w.ReplacePlayerBaseOverrides({{0, {{AV::SpeedMult, 0.f}}}}));
  CHECK(actor.GetMaximumValues().health == 220.f);
  CHECK(actor.GetActorValues().healRate == 0.f);

  face.raceId = khajiit;
  actor.SetAppearance(&face);
  CHECK(actor.GetMaximumValues().health == 180.f);
  CHECK(actor.GetActorValues().staminaRate == GetBaseActorValues(&w, 0x7, khajiit, {}).staminaRate);
  w.ReplacePlayerBaseOverrides({{0, {{AV::CarryWeight, 360.f}, {AV::SpeedMult, 120.f}}},
                                {khajiit, {{AV::CarryWeight, 280.f}}}});
  CHECK(w.PlayerBaseFieldsFor(khajiit).at(AV::CarryWeight) == 280.f);
  CHECK(w.PlayerBaseFieldsFor(khajiit).at(AV::SpeedMult) == 120.f);
  CHECK(w.PlayerBaseFieldsFor(nord).at(AV::CarryWeight) == 360.f);
  CHECK(actor.GetMaximumValues().health == GetBaseActorValues(&w, 0x7, khajiit, {}, false).health);
  w.ReplacePlayerBaseOverrides({});
  CHECK(w.PlayerBaseFieldsFor(khajiit).empty());
  const auto restored = GetBaseActorValues(&w, 0x7, khajiit, {}, false);
  CHECK(actor.GetMaximumValues().health == restored.health);
  CHECK(actor.GetActorValues().healRate == restored.healRate);
  CHECK(actor.GetActorValues().healthPercentage == 0.25f);
  CHECK(actor.GetActorValues().staminaPercentage == 0.75f);
  world.DestroyActor(actorId);
}

// Thornswood #10756. Their race starts with less than their record takes off,
// and they were given a person's 100 for it.
TEST_CASE("An animal has the values its record gives it",
          "[GetBaseActorValues][espm]")
{
  PartOne world;
  world.AttachEspm(&GetEspmLoader());
  const auto values = [&](uint32_t baseId) {
    return GetBaseActorValues(&world.worldState, baseId, 0, {});
  };
  constexpr uint32_t chicken = 0xa91a0, hare = 0x6dc9d, wildGoat = 0x2ebe2,
                     horker = 0x23ab1, farmGoat = 0x4359c,
                     dragonPriest = 0x2025c;

  for (const uint32_t animal : { chicken, hare, wildGoat, horker }) {
    CAPTURE(animal);
    CHECK(values(animal).magicka == 0.f);
    CHECK(values(animal).health > 0.f);
  }

  // Nothing is left of its race's 25 health once the record has taken 25 off:
  // it has what the Creation Kit worked out from its class and level.
  CHECK(values(farmGoat).health == 22.f);
  CHECK(values(farmGoat).magicka == 0.f);
  CHECK(values(farmGoat).stamina == 8.f);

  CHECK(values(dragonPriest).stamina == 0.f);
}
