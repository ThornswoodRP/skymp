#include "ActionListener.h"
#include "ActorCombatValues.h"
#include "HitMessage.h"
#include "HitMods.h"
#include "PerkEntryPoints.h"
#include "SpellCastMessage.h"
#include "TestUtils.hpp"
#include "formulas/TES5DamageFormula.h"
#include "gamemode_events/GameModeEvent.h"
#include <catch2/catch_all.hpp>
#include <chrono>
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

// Thornswood #10532, #10533. What a spell does to its caster's values and to
// those of whoever it lands on is the server's to hold: it works out every
// hit and keeps everybody's health. Until this only Healing and Oakflesh, by
// their form ids, did anything there.

espm::Loader& GetEspmLoader();

namespace {
using namespace std::chrono_literals;

constexpr uint32_t kValueCaster = 0xff000A00;
constexpr uint32_t kValueFriend = 0xff000A01;
constexpr uint32_t kValueFar = 0xff000A02;
constexpr uint32_t kValueFastHealing = 0x2f3b8;  // 50 at once, on oneself
constexpr uint32_t kValueHealOther = 0x12fd2;    // 75 at once, on an actor
constexpr uint32_t kValueHealingHands = 0x4d3f2; // 10 a second, on an actor
constexpr uint32_t kValueGrandHealing = 0xb62ee; // 200, and 200 in 15 feet
constexpr uint32_t kValueOakflesh = 0x5ad5c;     // 40 armour, 60 s
constexpr uint32_t kValueStoneflesh = 0x5ad5d;   // 60 armour, 60 s
constexpr uint32_t kValueFrostbite = 0x2b96b;    // slows by half for 4 s
constexpr uint32_t kValueFlames = 0x12fcd;

class HealedListener : public FakeListener
{
public:
  bool OnMpApiEvent(const GameModeEvent& event) override
  {
    if (std::string(event.GetName()) == "onSpellHealed") {
      heard.push_back(event.GetArgumentsJsonArray());
    }
    return true;
  }

  std::vector<std::string> heard;
};

// The caster is on user 0 with the friend one step away and a third person
// 25 feet off. The world's clock is the test's.
struct SpellValuesWorld
{
  PartOne p;
  std::chrono::system_clock::time_point now = std::chrono::system_clock::now();

  SpellValuesWorld()
  {
    p.AttachEspm(&GetEspmLoader());
    p.SetDamageFormula(
      std::make_unique<TES5DamageFormula>(DamageFormulaWithoutCriticals()));
    DoConnect(p, 0);
    p.CreateActor(kValueCaster, { 0, 0, 0 }, 0, 0x3c);
    p.CreateActor(kValueFriend, { 0, 100, 0 }, 0, 0x3c);
    p.CreateActor(kValueFar, { 0, 25 * 21.3333f + 100, 0 }, 0, 0x3c);
    p.SetUserActor(0, kValueCaster);
    for (const auto id : { kValueCaster, kValueFriend, kValueFar }) {
      At(id).ForceSubscriptionsUpdate();
    }
    p.worldState.SetTimerClock([this] { return now; });
  }
  ~SpellValuesWorld() { p.worldState.SetTimerClock({}); }

  MpActor& At(uint32_t id) { return p.worldState.GetFormAt<MpActor>(id); }
  MpActor& Caster() { return At(kValueCaster); }
  MpActor& Friend() { return At(kValueFriend); }

  void Hold(uint32_t spell)
  {
    Caster().AddSpell(spell);
    Equipment equipment;
    equipment.rightSpell = spell;
    Caster().SetEquipment(equipment);
  }
  void Cast(uint32_t spell, bool stop = false)
  {
    RawMessageData raw{};
    raw.userId = 0;
    SpellCastMessage cast;
    cast.data.caster = 0x14;
    cast.data.spell = spell;
    cast.data.castingSource = 1;
    cast.data.interruptCast = stop;
    p.GetActionListener().OnSpellCast(raw, cast);
  }
  void Hit(uint32_t spell, uint32_t target)
  {
    RawMessageData raw{};
    raw.userId = 0;
    HitMessage hit;
    hit.data.aggressor = 0x14;
    hit.data.target = target;
    hit.data.source = spell;
    p.GetActionListener().OnHit(raw, hit);
  }
  void Pass(std::chrono::seconds time)
  {
    for (int64_t i = 0; i < time.count(); ++i) {
      now += 1s;
      p.Tick();
    }
  }
  float Health(uint32_t id)
  {
    return At(id).GetActorValues().healthPercentage *
      At(id).GetMaximumValues().health;
  }
  void Wound(uint32_t id, float health)
  {
    At(id).SetPercentage(espm::ActorValue::Health,
                         health / At(id).GetMaximumValues().health);
  }
};
}

TEST_CASE("A heal cast on oneself heals on the server", "[SpellValues][espm]")
{
  SpellValuesWorld w;
  w.Wound(kValueCaster, 20.f);
  w.Hold(kValueFastHealing);
  w.Cast(kValueFastHealing);
  REQUIRE(w.Health(kValueCaster) == Catch::Approx(70.f));
  // The report that follows says the same and is not refused.
  REQUIRE_FALSE(w.Caster().ShouldSkipRestoration());
  // Nobody else.
  w.Wound(kValueFriend, 20.f);
  w.Cast(kValueFastHealing);
  REQUIRE(w.Health(kValueFriend) == Catch::Approx(20.f));
  REQUIRE(w.Health(kValueCaster) == Catch::Approx(100.f));
}

TEST_CASE("The College's strain keeps a heal from landing",
          "[SpellValues][espm]")
{
  SpellValuesWorld w;
  w.Wound(kValueCaster, 20.f);
  w.Hold(kValueFastHealing);
  w.Caster().SetGamemodeValueAdds(
    { { espm::ActorValue::RestorationMod, -1000000.f } });
  w.Cast(kValueFastHealing);
  REQUIRE(w.Health(kValueCaster) == Catch::Approx(20.f));
}

TEST_CASE("Heal Other heals whoever it lands on, once for each cast",
          "[SpellValues][espm]")
{
  SpellValuesWorld w;
  w.Wound(kValueCaster, 20.f);
  w.Wound(kValueFriend, 10.f);
  w.Hold(kValueHealOther);
  // No cast, no heal: a hit alone is the client's word.
  w.Hit(kValueHealOther, kValueFriend);
  REQUIRE(w.Health(kValueFriend) == Catch::Approx(10.f));

  w.Cast(kValueHealOther);
  REQUIRE(w.Health(kValueFriend) == Catch::Approx(10.f));
  w.Hit(kValueHealOther, kValueFriend);
  REQUIRE(w.Health(kValueFriend) == Catch::Approx(85.f));
  w.Wound(kValueFriend, 10.f);
  w.Hit(kValueHealOther, kValueFriend);
  REQUIRE(w.Health(kValueFriend) == Catch::Approx(10.f));
  REQUIRE(w.Health(kValueCaster) == Catch::Approx(20.f));
}

TEST_CASE("The gamemode hears what a spell healed somebody else",
          "[SpellValues][espm]")
{
  SpellValuesWorld w;
  auto listener = std::make_shared<HealedListener>();
  w.p.AddListener(listener);
  w.Wound(kValueFriend, 80.f);
  w.Hold(kValueHealOther);
  w.Cast(kValueHealOther);
  w.Hit(kValueHealOther, kValueFriend);
  REQUIRE(listener->heard.size() == 1);
  const auto args = nlohmann::json::parse(listener->heard[0]);
  REQUIRE(args[0] == kValueFriend);
  REQUIRE(args[1] == kValueCaster);
  REQUIRE(args[2] == kValueHealOther);
  REQUIRE(args[3].get<float>() == Catch::Approx(20.f)); // What was missing.

  // Nobody hurt, nothing to say; nor of what one heals oneself.
  w.Cast(kValueHealOther);
  w.Hit(kValueHealOther, kValueFriend);
  w.Wound(kValueCaster, 20.f);
  w.Hold(kValueFastHealing);
  w.Cast(kValueFastHealing);
  REQUIRE(listener->heard.size() == 1);

  // An area heal says it once for each it reached.
  w.Wound(kValueCaster, 20.f);
  w.Wound(kValueFriend, 20.f);
  w.Hold(kValueGrandHealing);
  w.Cast(kValueGrandHealing);
  REQUIRE(listener->heard.size() == 2);
}

TEST_CASE("Healing Hands heals for as long as it is held",
          "[SpellValues][espm]")
{
  SpellValuesWorld w;
  w.Wound(kValueFriend, 10.f);
  w.Hold(kValueHealingHands);
  w.Cast(kValueHealingHands);
  for (int i = 0; i < 3; ++i) {
    w.Hit(kValueHealingHands, kValueFriend);
    w.Pass(1s);
  }
  REQUIRE(w.Health(kValueFriend) == Catch::Approx(40.f));
  w.Cast(kValueHealingHands, true);
  w.Pass(30s);
  w.Hit(kValueHealingHands, kValueFriend);
  w.Pass(2s);
  REQUIRE(w.Health(kValueFriend) == Catch::Approx(40.f));
}

TEST_CASE("Grand Healing heals its caster and those around, not whoever the "
          "caster fights",
          "[SpellValues][espm]")
{
  SpellValuesWorld w;
  for (const auto id : { kValueCaster, kValueFriend, kValueFar }) {
    w.Wound(id, 20.f);
  }
  w.Hold(kValueGrandHealing);
  w.Cast(kValueGrandHealing);
  REQUIRE(w.Health(kValueCaster) == Catch::Approx(100.f));
  REQUIRE(w.Health(kValueFriend) == Catch::Approx(100.f));
  REQUIRE(w.Health(kValueFar) == Catch::Approx(20.f));

  // Its hit on those around gives them nothing a second time.
  w.Wound(kValueFriend, 20.f);
  w.Hit(kValueGrandHealing, kValueFriend);
  REQUIRE(w.Health(kValueFriend) == Catch::Approx(20.f));

  REQUIRE_FALSE(PerkEntryPoints::IsFighting(w.Friend(), w.Caster()));
  w.Friend().SetLastHitTime(kValueCaster, std::chrono::steady_clock::now());
  REQUIRE(PerkEntryPoints::IsFighting(w.Friend(), w.Caster()));
  REQUIRE(PerkEntryPoints::IsFighting(w.Caster(), w.Friend()));
  w.Cast(kValueGrandHealing);
  REQUIRE(w.Health(kValueFriend) == Catch::Approx(20.f));

  w.Friend().SetLastHitTime(kValueCaster,
                            std::chrono::steady_clock::now() - 31s);
  w.Cast(kValueGrandHealing);
  REQUIRE(w.Health(kValueFriend) == Catch::Approx(100.f));
}

TEST_CASE("An armour spell takes the place of the one before it",
          "[SpellValues][espm]")
{
  SpellValuesWorld w;
  const auto armour = [&] {
    return w.Caster().GetHeldValueDelta(espm::ActorValue::DamageResist);
  };
  w.Hold(kValueOakflesh);
  w.Cast(kValueOakflesh);
  REQUIRE(armour() == 40.f);
  w.Pass(30s);
  w.Hold(kValueStoneflesh);
  w.Cast(kValueStoneflesh);
  REQUIRE(armour() == 60.f);
  // Oakflesh's minute is up; Stoneflesh's is not.
  w.Pass(31s);
  REQUIRE(armour() == 60.f);
  w.Pass(30s);
  REQUIRE(armour() == 0.f);
}

TEST_CASE("Stoneskin adds to an armour spell and to nothing else",
          "[SpellValues][espm]")
{
  SpellValuesWorld w;
  w.Caster().SetGamemodeHitMods(
    HitMods::FromNames({ { "armourSpellAdd", 20 } }));
  const auto armour = [&] {
    return w.Caster().GetHeldValueDelta(espm::ActorValue::DamageResist);
  };
  w.Hold(kValueOakflesh);
  w.Cast(kValueOakflesh);
  REQUIRE(armour() == 60.f);
  w.Pass(61s);
  REQUIRE(armour() == 0.f);
}

TEST_CASE("Frostbite slows whoever it lands on and gives the speed back",
          "[SpellValues][espm]")
{
  SpellValuesWorld w;
  const auto speed = [&](uint32_t id) {
    return w.At(id).GetHeldValueDelta(espm::ActorValue::SpeedMult);
  };
  w.Hold(kValueFrostbite);
  w.Cast(kValueFrostbite);
  w.Hit(kValueFrostbite, kValueFriend);
  w.Hit(kValueFrostbite, kValueFriend);
  const float slowed = speed(kValueFriend);
  REQUIRE(slowed < 0.f);
  REQUIRE(slowed >= -50.f); // Two hits don't add up.
  REQUIRE(speed(kValueCaster) == 0.f);
  REQUIRE(w.Friend().GetFightTarget() == kValueCaster);
  w.Pass(5s);
  REQUIRE(speed(kValueFriend) == 0.f);
}

TEST_CASE("What a spell takes from health stays the hit's damage alone",
          "[SpellValues][espm]")
{
  SpellValuesWorld w;
  SpellCastData data;
  data.caster = kValueCaster;
  data.target = kValueFriend;
  data.spell = kValueFlames;
  const float damage = w.p.CalculateDamage(w.Caster(), w.Friend(), data);
  REQUIRE(damage > 0.f);
  const float before = w.Health(kValueFriend);
  w.Hold(kValueFlames);
  w.Cast(kValueFlames);
  w.Hit(kValueFlames, kValueFriend);
  w.Pass(5s);
  REQUIRE(w.Health(kValueFriend) == Catch::Approx(before - damage));
}

TEST_CASE("Two people who struck each other are fighting for half a minute, "
          "and strangers never are",
          "[SpellValues]")
{
  PartOne p;
  p.CreateActor(kValueCaster, { 0, 0, 0 }, 0, 0x3c);
  p.CreateActor(kValueFriend, { 0, 0, 0 }, 0, 0x3c);
  auto& a = p.worldState.GetFormAt<MpActor>(kValueCaster);
  auto& b = p.worldState.GetFormAt<MpActor>(kValueFriend);
  REQUIRE_FALSE(PerkEntryPoints::IsFighting(a, b));
  a.SetLastHitTime(kValueFriend, std::chrono::steady_clock::now());
  REQUIRE(PerkEntryPoints::IsFighting(a, b));
  REQUIRE(PerkEntryPoints::IsFighting(b, a));
}
