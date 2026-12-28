#include "SpellWards.h"
#include "ActionListener.h"
#include "AttackTimingsForTests.h"
#include "HitMessage.h"
#include "SpellCastMessage.h"
#include "TestUtils.hpp"
#include "formulas/TES5DamageFormula.h"
#include <catch2/catch_all.hpp>
#include <chrono>
#include <cmath>
#include <memory>
#include <nlohmann/json.hpp>
#include <optional>
#include <string>
#include <vector>

// Thornswood #10535. A ward stops the spells that come at it until it breaks.
// Until this the server worked out their damage without asking for one.

espm::Loader& GetEspmLoader();

namespace {
using namespace std::chrono_literals;

constexpr uint32_t kWardMage = 0xff000C00;
constexpr uint32_t kWardHolder = 0xff000C01;

constexpr uint32_t kWardLesser = 0x13018;    // 40 in Skyrim's own record
constexpr uint32_t kWardSteadfast = 0x211f1; // 60
constexpr uint32_t kWardFirebolt = 0x12fd0;  // 25
constexpr uint32_t kWardFlames = 0x12fcd;    // 8 a second
constexpr uint32_t kWardParalyze = 0x5ad5f;
constexpr uint32_t kWardHealOther = 0x12fd2;
constexpr uint32_t kWardFist = 0x1f4;

class WardListener : public FakeListener
{
public:
  bool OnMpApiEvent(const GameModeEvent& event) override
  {
    if (std::string(event.GetName()) == "onWardHit") {
      heard.push_back(nlohmann::json::parse(event.GetArgumentsJsonArray()));
    }
    return true;
  }
  std::vector<nlohmann::json> heard;
};

struct WardsWorld
{
  PartOne p;
  std::shared_ptr<WardListener> listener = std::make_shared<WardListener>();
  std::optional<TestTimerClock> clock;

  WardsWorld()
  {
    p.AttachEspm(&GetEspmLoader());
    p.AddListener(listener);
    p.SetDamageFormula(
      std::make_unique<TES5DamageFormula>(DamageFormulaWithoutCriticals()));
    DoConnect(p, 0);
    DoConnect(p, 1);
    p.CreateActor(kWardMage, { 0, 0, 0 }, 0, 0x3c);
    // Facing the mage: a heading of 180 degrees looks down the Y axis.
    p.CreateActor(kWardHolder, { 0, 60, 0 }, 180, 0x3c);
    p.SetUserActor(0, kWardMage);
    p.SetUserActor(1, kWardHolder);
    clock.emplace(p.worldState);
  }

  MpActor& At(uint32_t id) { return p.worldState.GetFormAt<MpActor>(id); }
  MpActor& Mage() { return At(kWardMage); }
  MpActor& Holder() { return At(kWardHolder); }
  float Power() { return SpellWards::PowerOf(Holder()); }
  float Lost()
  {
    return (1.f - Holder().GetActorValues().healthPercentage) *
      Holder().GetMaximumValues().health;
  }

  void Cast(uint32_t user, uint32_t spell, bool interrupt = false)
  {
    const auto id = user ? kWardHolder : kWardMage;
    At(id).AddSpell(spell);
    Equipment equipment;
    equipment.rightSpell = spell;
    At(id).SetEquipment(equipment);
    RawMessageData raw{};
    raw.userId = user;
    SpellCastMessage cast;
    cast.data.caster = 0x14;
    cast.data.spell = spell;
    cast.data.castingSource = 1;
    cast.data.interruptCast = interrupt;
    p.GetActionListener().OnSpellCast(raw, cast);
  }
  void Hit(uint32_t source)
  {
    RawMessageData raw{};
    raw.userId = 0;
    HitMessage hit;
    hit.data.aggressor = 0x14;
    hit.data.target = kWardHolder;
    hit.data.source = source;
    p.GetActionListener().OnHit(raw, hit);
  }
  void Strike(uint32_t spell)
  {
    Cast(0, spell);
    Hit(spell);
  }
};
}

TEST_CASE("A ward stops spells until it breaks", "[SpellWards][espm]")
{
  WardsWorld w;
  w.Strike(kWardFirebolt);
  const float bolt = w.Lost();
  REQUIRE(bolt > 0.f);
  REQUIRE(w.listener->heard.empty());

  w.Cast(1, kWardLesser);
  const float whole = w.Power();
  REQUIRE(whole > bolt);

  w.Strike(kWardFirebolt);
  REQUIRE(w.Lost() == Catch::Approx(bolt));
  REQUIRE(w.Power() == Catch::Approx(whole - bolt));
  REQUIRE(w.listener->heard.size() == 1);
  REQUIRE(w.listener->heard[0][0] == kWardHolder);
  REQUIRE(w.listener->heard[0][1] == kWardMage);
  REQUIRE(w.listener->heard[0][2] == kWardFirebolt);
  REQUIRE(w.listener->heard[0][3].get<float>() == Catch::Approx(bolt));
  REQUIRE(w.listener->heard[0][4].get<float>() ==
          Catch::Approx(whole - bolt));

  // The last one breaks it, and only what is left of the bolt goes through.
  size_t strikes = 1;
  while (w.Power() > 0.f) {
    REQUIRE(w.Lost() == Catch::Approx(bolt));
    w.Strike(kWardFirebolt);
    ++strikes;
    REQUIRE(strikes * bolt < whole + bolt);
  }
  REQUIRE(w.Lost() == Catch::Approx(bolt + strikes * bolt - whole));
  REQUIRE(w.listener->heard.size() == strikes);
  REQUIRE(w.listener->heard.back()[4].get<float>() == 0.f);

  // The hand that still holds the broken one has none.
  w.Cast(1, kWardLesser);
  REQUIRE(w.Power() == 0.f);
  w.Cast(1, kWardLesser, true);
  w.Cast(1, kWardLesser);
  REQUIRE(w.Power() == Catch::Approx(whole));
}

TEST_CASE("A ward stops nothing once it is let go", "[SpellWards][espm]")
{
  WardsWorld w;
  w.Cast(1, kWardSteadfast);
  REQUIRE(w.Power() > 0.f);
  w.Cast(1, kWardSteadfast, true);
  REQUIRE(w.Power() == 0.f);
  w.Strike(kWardFirebolt);
  REQUIRE(w.Lost() > 0.f);
  REQUIRE(w.listener->heard.empty());
}

TEST_CASE("A ward stops neither a blow, nor a spell from behind, nor a heal",
          "[SpellWards][espm]")
{
  WardsWorld w;
  w.Cast(1, kWardSteadfast);
  const float whole = w.Power();

  SECTION("A blow")
  {
    w.Hit(kWardFist);
    REQUIRE(w.Lost() > 0.f);
  }
  SECTION("From behind")
  {
    w.Holder().SetAngle({ 0, 0, 0 });
    w.Strike(kWardFirebolt);
    REQUIRE(w.Lost() > 0.f);
  }
  SECTION("A heal")
  {
    w.Holder().DamageActorValue(espm::ActorValue::Health, 50.f);
    const float hurt = w.Lost();
    w.Strike(kWardHealOther);
    REQUIRE(w.Lost() < hurt);
  }
  REQUIRE(w.Power() == Catch::Approx(whole));
  REQUIRE(w.listener->heard.empty());
}

TEST_CASE("A stream wears a ward down by the second, however often it is told",
          "[SpellWards][espm]")
{
  WardsWorld w;
  w.Cast(1, kWardSteadfast);
  const float whole = w.Power();
  w.Cast(0, kWardFlames);
  w.Hit(kWardFlames);
  const float second = whole - w.Power();
  REQUIRE(second > 0.f);
  for (int i = 0; i < 10; ++i) {
    w.clock->Advance(100ms);
    w.Hit(kWardFlames);
  }
  REQUIRE(whole - w.Power() == Catch::Approx(2 * second).epsilon(0.01));
  REQUIRE(w.Lost() == 0.f);
}

TEST_CASE("Paralyze weighs on a ward what it costs to cast",
          "[SpellWards][espm]")
{
  WardsWorld w;
  SECTION("A whole ward it outweighs breaks, and it lands")
  {
    w.Cast(1, kWardLesser);
    w.Strike(kWardParalyze);
    REQUIRE(w.Power() == 0.f);
    REQUIRE(w.Holder().IsFrozen());
  }
  SECTION("With none it lands")
  {
    w.Strike(kWardParalyze);
    REQUIRE(w.Holder().IsFrozen());
  }
}
