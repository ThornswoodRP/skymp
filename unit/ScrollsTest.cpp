#include "ActionListener.h"
#include "AttackTimingsForTests.h"
#include "HitMessage.h"
#include "SpellCastMessage.h"
#include "SpellLanding.h"
#include "TestUtils.hpp"
#include "formulas/TES5DamageFormula.h"
#include "libespm/espm.h"
#include <algorithm>
#include <catch2/catch_all.hpp>
#include <chrono>
#include <memory>
#include <optional>

// Thornswood #10537. A scroll does what its spell does and is used up. Until
// this the server refused the cast and the hits of every one.

espm::Loader& GetEspmLoader();

namespace {
constexpr uint32_t kScrollReader = 0xff000D00;
constexpr uint32_t kScrollTarget = 0xff000D01;
constexpr uint32_t kScrollFirebolt = 0x96598;  // 15, aimed
constexpr uint32_t kScrollParalyze = 0xa449d;  // 10 s, aimed
constexpr uint32_t kScrollFastHeal = 0x965af;  // 45, on oneself
constexpr uint32_t kScrollHealOther = 0xa44c1; // 45, on an actor

struct ScrollsWorld
{
  PartOne p;
  std::optional<TestTimerClock> clock;

  ScrollsWorld()
  {
    p.AttachEspm(&GetEspmLoader());
    p.SetDamageFormula(
      std::make_unique<TES5DamageFormula>(DamageFormulaWithoutCriticals()));
    DoConnect(p, 0);
    DoConnect(p, 1);
    p.CreateActor(kScrollReader, { 0, 0, 0 }, 0, 0x3c);
    p.CreateActor(kScrollTarget, { 0, 60, 0 }, 0, 0x3c);
    p.SetUserActor(0, kScrollReader);
    p.SetUserActor(1, kScrollTarget);
    Reader().ForceSubscriptionsUpdate();
    Target().ForceSubscriptionsUpdate();
    clock.emplace(p.worldState);
  }

  MpActor& Reader()
  {
    return p.worldState.GetFormAt<MpActor>(kScrollReader);
  }
  MpActor& Target()
  {
    return p.worldState.GetFormAt<MpActor>(kScrollTarget);
  }
  static float LostBy(MpActor& actor)
  {
    return (1.f - actor.GetActorValues().healthPercentage) *
      actor.GetMaximumValues().health;
  }
  uint32_t Left(uint32_t scroll)
  {
    return Reader().GetInventory().GetItemCount(scroll);
  }

  void Hold(uint32_t scroll)
  {
    Equipment equipment;
    Inventory::Entry entry(scroll, 1);
    entry.SetWorn(Inventory::Worn::Right);
    equipment.inv.entries.push_back(entry);
    Reader().SetEquipment(equipment);
  }
  // How many games near saw it cast.
  size_t Cast(uint32_t scroll)
  {
    p.Messages().clear();
    RawMessageData raw{};
    raw.userId = 0;
    SpellCastMessage cast;
    cast.data.caster = 0x14;
    cast.data.spell = scroll;
    cast.data.castingSource = 1;
    p.GetActionListener().OnSpellCast(raw, cast);
    return std::count_if(
      p.Messages().begin(), p.Messages().end(), [](const auto& sent) {
        return dynamic_cast<SpellCastMessage*>(sent.message.get()) != nullptr;
      });
  }
  void Hit(uint32_t scroll)
  {
    RawMessageData raw{};
    raw.userId = 0;
    HitMessage hit;
    hit.data.aggressor = 0x14;
    hit.data.target = kScrollTarget;
    hit.data.source = scroll;
    p.GetActionListener().OnHit(raw, hit);
  }
};
}

TEST_CASE("A scroll does its spell's damage and is used up",
          "[Scrolls][espm]")
{
  ScrollsWorld w;
  w.Reader().AddItem(kScrollFirebolt, 2);
  w.Hold(kScrollFirebolt);
  REQUIRE(w.Cast(kScrollFirebolt) == 1);
  REQUIRE(w.Left(kScrollFirebolt) == 1);
  w.Hit(kScrollFirebolt);
  const float bolt = w.LostBy(w.Target());
  REQUIRE(bolt > 0.f);

  // One cast lands once on one target.
  w.Hit(kScrollFirebolt);
  REQUIRE(w.LostBy(w.Target()) == Catch::Approx(bolt));

  // The last one is out of the hand in the game before the cast is told.
  w.Reader().SetEquipment({});
  REQUIRE(w.Cast(kScrollFirebolt) == 1);
  REQUIRE(w.Left(kScrollFirebolt) == 0);
  w.Hit(kScrollFirebolt);
  REQUIRE(w.LostBy(w.Target()) == Catch::Approx(2 * bolt));

  // With none left there is no cast and no hit.
  REQUIRE(w.Cast(kScrollFirebolt) == 0);
  w.Hit(kScrollFirebolt);
  REQUIRE(w.LostBy(w.Target()) == Catch::Approx(2 * bolt));
}

TEST_CASE("A scroll that was not in the hand is not cast",
          "[Scrolls][espm]")
{
  ScrollsWorld w;
  w.Reader().AddItem(kScrollFirebolt, 1);
  SECTION("Never held") {}
  SECTION("Put away for a spell")
  {
    w.Hold(kScrollFirebolt);
    Equipment equipment;
    equipment.rightSpell = 0x12fd0;
    w.Reader().SetEquipment(equipment);
  }
  REQUIRE(w.Cast(kScrollFirebolt) == 0);
  REQUIRE(w.Left(kScrollFirebolt) == 1);
  w.Hit(kScrollFirebolt);
  REQUIRE(w.LostBy(w.Target()) == 0.f);
}

TEST_CASE("A scroll needs no spell known", "[Scrolls][espm]")
{
  ScrollsWorld w;
  w.Reader().AddItem(kScrollParalyze, 1);
  w.Hold(kScrollParalyze);
  REQUIRE(w.Cast(kScrollParalyze) == 1);
  w.Hit(kScrollParalyze);
  REQUIRE(w.Target().IsFrozen());
}

TEST_CASE("A scroll heals whoever reads it, or whoever it is read at",
          "[Scrolls][espm]")
{
  ScrollsWorld w;
  SECTION("Fast Healing")
  {
    w.Reader().DamageActorValue(espm::ActorValue::Health, 60.f);
    const float hurt = w.LostBy(w.Reader());
    w.Reader().AddItem(kScrollFastHeal, 1);
    w.Hold(kScrollFastHeal);
    REQUIRE(w.Cast(kScrollFastHeal) == 1);
    REQUIRE(w.LostBy(w.Reader()) == Catch::Approx(hurt - 45.f));
  }
  SECTION("Heal Other")
  {
    w.Target().DamageActorValue(espm::ActorValue::Health, 60.f);
    const float hurt = w.LostBy(w.Target());
    w.Reader().AddItem(kScrollHealOther, 1);
    w.Hold(kScrollHealOther);
    REQUIRE(w.Cast(kScrollHealOther) == 1);
    w.Hit(kScrollHealOther);
    REQUIRE(w.LostBy(w.Target()) == Catch::Approx(hurt - 45.f));
  }
}

TEST_CASE("A scroll reads as a spell cast once", "[Scrolls][espm]")
{
  ScrollsWorld w;
  auto& cache = w.p.worldState.GetEspmCache();
  const auto& browser = GetEspmLoader().GetBrowser();
  for (const auto id :
       { kScrollFirebolt, kScrollParalyze, kScrollFastHeal,
         kScrollHealOther }) {
    const auto cast = SpellLanding::ReadHandCast(browser.LookupById(id), cache);
    REQUIRE(cast.has_value());
    REQUIRE(cast->castType == espm::SPEL::CastType::FireAndForget);
    REQUIRE(cast->effects.size() >= 1);
  }
}
