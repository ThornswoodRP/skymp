#include "WeaponMagic.h"
#include "ActionListener.h"
#include "ActorCombatValues.h"
#include "AttackTimingsForTests.h"
#include "HitMessage.h"
#include "PoisonWeaponMessage.h"
#include "RefillWeaponMessage.h"
#include "TestUtils.hpp"
#include "UpdateEquipmentMessage.h"
#include "WeaponCharge.h"
#include "formulas/TES5DamageFormula.h"
#include "gamemode_events/BlowEvent.h"
#include "gamemode_events/SpellHoldEvent.h"
#include <algorithm>
#include <catch2/catch_all.hpp>
#include <chrono>
#include <fmt/format.h>
#include <memory>
#include <optional>
#include <string>
#include <vector>

// Thornswood #10528 and #10529. An enchanted weapon's enchantment and the
// poison on a blade land with the blow. Until this the server, which works out
// every blow, counted the weapon's own damage alone.

PartOne& GetPartOne();

namespace {
using namespace std::chrono_literals;

constexpr uint32_t kEdgeStriker = 0xff000d00;
constexpr uint32_t kEdgeTarget = 0xff000d01;

constexpr uint32_t kEdgeDagger = 0x1397e;  // Iron Dagger, 4 damage
constexpr uint32_t kEdgeFire = 0x896ae;    // Fire, 5 health
constexpr uint32_t kEdgeFrost = 0x896bd;   // Frost, 5 health, and it slows
constexpr uint32_t kEdgeTires = 0x896ff;   // 5 stamina
constexpr uint32_t kEdgeFears = 0x8970b;   // Fear, 30 s
constexpr uint32_t kEdgeAbsorbs = 0x1d4ed; // Ebony Sword, Absorb Health
constexpr uint32_t kEdgeAbsorbsStamina = 0x1d55d;
constexpr uint32_t kEdgeFireEffect = 0x4605a;
constexpr uint32_t kEdgeBow = 0x13985;
constexpr uint32_t kEdgeArrow = 0x1397d;

constexpr uint32_t kEdgePoison = 0x3a5a4;    // Damage Health 15
constexpr uint32_t kEdgeLingers = 0x65a6f;   // 1 health a second for 10 s
constexpr uint32_t kEdgeTiring = 0x65a66;    // Damage Stamina 30
constexpr uint32_t kEdgeFreezing = 0x65a6a;  // Paralysis, 3 s
constexpr uint32_t kEdgeBurnsMore = 0x65a6b; // Weakness to Fire 40%, 30 s
constexpr uint32_t kEdgePetty = 0x2e4e3;     // Filled petty soul gem
constexpr uint32_t kEdgeGrand = 0x2e4ff;     // Filled grand soul gem
constexpr uint32_t kEdgeStar = 0x63b27;      // Azura's Star
constexpr uint32_t kEdgeRazor = 0x240d2;     // Mehrunes' Razor: costs nothing
constexpr uint32_t kEdgePotion = 0x3eadd;    // Restore Health: no poison
constexpr uint32_t kEdgePoisonEffect = 0x3eb42;

// Expert, between two people.
constexpr float kEdgePeople = 0.75f;

class EdgeListener : public FakeListener
{
public:
  explicit EdgeListener(WorldState& worldState_)
    : worldState(worldState_)
  {
  }

  bool OnMpApiEvent(const GameModeEvent& event) override
  {
    const std::string name = event.GetName();
    if (name == "onBlow") {
      told.push_back(nlohmann::json::parse(event.GetArgumentsJsonArray())[3]);
      if (stop) {
        auto blow = dynamic_cast<BlowEvent*>(
          worldState.currentGameModeEventsStack.back());
        REQUIRE(blow);
        blow->SetDamage(0.f);
      }
    } else if (name == "onWeaponPoisoned") {
      poisoned.push_back(event.GetArgumentsJsonArray());
    } else if (name == "onSpellHold") {
      holds.push_back(event.GetArgumentsJsonArray());
    }
    return true;
  }

  std::vector<nlohmann::json> told;
  std::vector<std::string> holds;
  std::vector<std::string> poisoned;
  bool stop = false;

private:
  WorldState& worldState;
};

struct EdgeFight
{
  EdgeFight()
    : p(GetPartOne())
  {
    p.SetDamageFormula(
      std::make_unique<TES5DamageFormula>(DamageFormulaWithoutCriticals()));
    listener = std::make_shared<EdgeListener>(p.worldState);
    p.AddListener(listener);
    DoConnect(p, 0);
    p.CreateActor(kEdgeStriker, { 0, 40, 0 }, 180, 0x3c);
    p.CreateActor(kEdgeTarget, { 0, 0, 0 }, 0, 0x3c);
    p.SetUserActor(0, kEdgeStriker);
    Target().SetEquipment(Equipment());
    clock.emplace(p.worldState);
  }

  ~EdgeFight()
  {
    for (const uint32_t id : { kEdgeStriker, kEdgeTarget }) {
      if (p.worldState.LookupFormById(id)) {
        p.DestroyActor(id);
      }
    }
    DoDisconnect(p, 0);
    auto& ls = p.worldState.listeners;
    ls.erase(std::remove(ls.begin(), ls.end(), listener), ls.end());
  }

  MpActor& Striker() { return p.worldState.GetFormAt<MpActor>(kEdgeStriker); }
  MpActor& Target() { return p.worldState.GetFormAt<MpActor>(kEdgeTarget); }

  // What the last blow took of this value, in points.
  float Taken(espm::ActorValue av)
  {
    const auto values = Target().GetChangeForm().actorValues;
    const auto most = Target().GetMaximumValues();
    switch (av) {
      case espm::ActorValue::Health:
        return (1.f - values.healthPercentage) * most.health;
      case espm::ActorValue::Stamina:
        return (1.f - values.staminaPercentage) * most.stamina;
      default:
        FAIL("not a value these tests ask about");
        return 0.f;
    }
  }
  float Hurt() { return Taken(espm::ActorValue::Health); }

  void Hold(uint32_t weapon, Inventory::ExtraData extra = {})
  {
    Inventory pack;
    pack.AddItems({ Inventory::Entry(weapon, 1, extra) });
    Equipment eq;
    extra.worn_ = true;
    eq.inv.entries.push_back(Inventory::Entry(weapon, 1, extra));
    if (weapon == kEdgeBow) {
      pack.AddItem(kEdgeArrow, 10);
      eq.inv.entries.push_back(Worn(kEdgeArrow));
    }
    Striker().SetInventory(pack);
    Striker().SetEquipment(eq);
  }

  void Strike(uint32_t source, bool bash = false)
  {
    Striker().SetLastHitTime(kEdgeTarget,
                             std::chrono::steady_clock::now() - 10s);
    RawMessageData raw{};
    raw.userId = 0;
    HitMessage hit;
    hit.data.aggressor = 0x14;
    hit.data.target = kEdgeTarget;
    hit.data.source = source;
    hit.data.isBashAttack = bash;
    p.GetActionListener().OnHit(raw, hit);
  }

  void Poison(uint32_t poison, uint32_t weapon = kEdgeDagger,
              bool isLeft = false)
  {
    RawMessageData raw{};
    raw.userId = 0;
    PoisonWeaponMessage msg;
    msg.poisonId = poison;
    msg.weaponId = weapon;
    msg.isLeft = isLeft;
    p.GetActionListener().OnPoisonWeapon(raw, msg);
  }

  void Refill(uint32_t gem, uint8_t soul, uint32_t weapon = kEdgeFire,
              bool isWorn = true, std::optional<float> before = std::nullopt)
  {
    RawMessageData raw{};
    raw.userId = 0;
    RefillWeaponMessage msg;
    msg.gemId = gem;
    msg.soul = soul;
    msg.weaponId = weapon;
    msg.isWorn = isWorn;
    msg.chargeBefore = before;
    p.GetActionListener().OnRefillWeapon(raw, msg);
  }

  // What the weapon in the right hand has left, the same on what is worn and
  // in the pack. None is full.
  std::optional<float> Left(uint32_t weapon = kEdgeFire)
  {
    std::optional<float> worn, kept;
    for (const auto& e : Striker().GetEquipment().inv.entries) {
      if (e.baseId == weapon && e.GetWorn() == Inventory::Worn::Right) {
        worn = e.chargePercent;
      }
    }
    for (const auto& e : Striker().GetInventory().entries) {
      if (e.baseId == weapon && (!kept || e.chargePercent == worn)) {
        kept = e.chargePercent;
      }
    }
    CHECK(worn == kept);
    return worn;
  }

  // The charge messages the striker's game got since the last look.
  std::vector<nlohmann::json> ChargeTold()
  {
    std::vector<nlohmann::json> res;
    for (const auto& m : p.Messages()) {
      if (m.j.contains("charge")) {
        res.push_back(m.j);
      }
    }
    p.Messages().clear();
    return res;
  }

  // The poison on the worn weapon and on the pack's own unit of it, which are
  // one thing.
  std::optional<uint32_t> PoisonOn(uint32_t weapon = kEdgeDagger)
  {
    std::optional<uint32_t> worn, kept;
    for (const auto& e : Striker().GetEquipment().inv.entries) {
      if (e.baseId == weapon && e.poisonId) {
        worn = e.poisonId;
      }
    }
    for (const auto& e : Striker().GetInventory().entries) {
      if (e.baseId == weapon && e.poisonId) {
        kept = e.poisonId;
      }
    }
    CHECK(worn == kept);
    return worn;
  }

  PartOne& p;
  std::shared_ptr<EdgeListener> listener;
  std::optional<TestTimerClock> clock;
};

// What the weapon alone does to this target.
float PlainBlow(uint32_t weapon = kEdgeDagger)
{
  EdgeFight f;
  f.Hold(weapon);
  f.Strike(weapon);
  REQUIRE(f.listener->told.size() >= 1);
  return f.listener->told[0]["damage"].get<float>();
}

Inventory::ExtraData MadeFire(float magnitude)
{
  Inventory::MadeEnchantment made;
  made.weapon = true;
  made.effects.push_back({ kEdgeFireEffect, magnitude, 0, 0 });
  Inventory::ExtraData extra;
  extra.enchantmentId = Inventory::MadeEnchantmentId(made);
  extra.madeEnchantment = made;
  extra.maxCharge = 500.f;
  return extra;
}

Inventory::Made Brew(uint32_t effect, float magnitude, uint32_t seconds = 0)
{
  Inventory::Made made;
  made.name = "Poison of Something";
  made.poison = true;
  made.effects.push_back({ effect, magnitude, 0, seconds });
  return made;
}
}

TEST_CASE("A fire enchantment burns with the blow", "[WeaponMagic][espm]")
{
  const float plain = PlainBlow();
  EdgeFight f;

  SECTION("One the record has")
  {
    f.Hold(kEdgeFire);
    f.Strike(kEdgeFire);
    CHECK(f.Hurt() == Catch::Approx(plain + 5.f * kEdgePeople));
    // The gamemode is asked about the weapon's own damage, then the magic.
    REQUIRE(f.listener->told.size() == 2);
    CHECK(f.listener->told[0]["spell"] == false);
    CHECK(f.listener->told[1]["spell"] == true);
    CHECK(f.listener->told[1]["damage"].get<float>() ==
          Catch::Approx(5.f * kEdgePeople));
  }
  SECTION("One somebody put on it")
  {
    f.Hold(kEdgeDagger, MadeFire(12.f));
    f.Strike(kEdgeDagger);
    CHECK(f.Hurt() == Catch::Approx(plain + 12.f * kEdgePeople));
  }
  SECTION("Resistance to fire, and to magic, takes its share")
  {
    f.Target().SetGamemodeValueAdds(ActorCombatValues::AddsFromNames(
      { { "fireResist", 50 }, { "magicResist", 20 } }));
    f.Hold(kEdgeFire);
    f.Strike(kEdgeFire);
    CHECK(f.Hurt() == Catch::Approx(plain + 5.f * kEdgePeople * 0.5f * 0.8f));
  }
  SECTION("A plain weapon has none")
  {
    f.Hold(kEdgeDagger);
    f.Strike(kEdgeDagger);
    CHECK(f.listener->told.size() == 1);
    CHECK(f.Hurt() == Catch::Approx(plain));
  }
}

TEST_CASE("An enchantment lands only with a blow that hurts",
          "[WeaponMagic][espm]")
{
  EdgeFight f;
  f.Hold(kEdgeFire);
  SECTION("A blow stopped whole")
  {
    f.listener->stop = true;
    f.Strike(kEdgeFire);
    CHECK(f.listener->told.size() == 1);
    CHECK(f.Hurt() == 0.f);
  }
  SECTION("A bash strikes with the grip")
  {
    f.Strike(kEdgeFire, true);
    CHECK(f.listener->told.size() == 1);
  }
  SECTION("Fists strike with no weapon")
  {
    f.Strike(0x1f4);
    CHECK(f.listener->told.size() == 1);
  }
}

TEST_CASE("What else an enchantment does lands on the server too",
          "[WeaponMagic][espm]")
{
  EdgeFight f;
  SECTION("Stamina damage")
  {
    f.Hold(kEdgeTires);
    f.Strike(kEdgeTires);
    CHECK(f.Taken(espm::ActorValue::Stamina) == Catch::Approx(5.f));
  }
  SECTION("Frost tires and slows, the slowness for its three seconds")
  {
    // A Nord's 50 resistance to frost halves both.
    f.Hold(kEdgeFrost);
    f.Strike(kEdgeFrost);
    CHECK(f.Taken(espm::ActorValue::Stamina) == Catch::Approx(5.f));
    CHECK(f.Target().GetHeldValueDelta(espm::ActorValue::SpeedMult) == -25.f);
    f.Strike(kEdgeFrost);
    CHECK(f.Target().GetHeldValueDelta(espm::ActorValue::SpeedMult) == -25.f);
    f.clock->Advance(3100ms);
    CHECK(f.Target().GetHeldValueDelta(espm::ActorValue::SpeedMult) == 0.f);
  }
  SECTION("Fear asks the gamemode how long, as the spell does")
  {
    f.Hold(kEdgeFears);
    f.Strike(kEdgeFears);
    REQUIRE(f.listener->holds.size() == 1);
    const auto mood = f.Target().GetMood();
    REQUIRE(mood);
    CHECK(mood->kind == SpellHolds::Kind::Fear);
    CHECK(mood->causerId == kEdgeStriker);
  }
  SECTION("Absorbed health goes to the striker")
  {
    f.Striker().DamageActorValue(espm::ActorValue::Health, 50.f);
    const float before =
      f.Striker().GetChangeForm().actorValues.healthPercentage;
    f.Hold(kEdgeAbsorbs);
    f.Strike(kEdgeAbsorbs);
    REQUIRE(f.listener->told.size() == 2);
    CHECK(f.listener->told[1]["damage"].get<float>() > 0.f);
    CHECK(f.Striker().GetChangeForm().actorValues.healthPercentage > before);
  }
  SECTION("Absorbed stamina leaves the target")
  {
    f.Hold(kEdgeAbsorbsStamina);
    f.Strike(kEdgeAbsorbsStamina);
    CHECK(f.Taken(espm::ActorValue::Stamina) > 0.f);
  }
}

TEST_CASE("Putting a poison on a blade spends the bottle and nothing else",
          "[WeaponMagic][espm]")
{
  EdgeFight f;
  f.Hold(kEdgeDagger);
  auto& person = f.Striker();
  person.AddItem(kEdgeDagger, 2); // Two more in the pack stay clean.
  person.AddItem(kEdgePoison, 2);

  f.Poison(kEdgePoison);
  CHECK(f.PoisonOn() == kEdgePoison);
  CHECK(person.GetInventory().GetItemCount(kEdgePoison) == 1);
  CHECK(person.GetInventory().GetItemCount(kEdgeDagger) == 3);
  uint32_t poisoned = 0;
  for (const auto& e : person.GetInventory().entries) {
    poisoned += e.baseId == kEdgeDagger && e.poisonId ? e.count : 0;
  }
  CHECK(poisoned == 1);
  const auto told = std::vector<std::string>{ fmt::format(
    "[{},{},{}]", kEdgeStriker, kEdgePoison, kEdgeDagger) };
  CHECK(f.listener->poisoned == told);

  SECTION("A second one waits until the first is off")
  {
    f.Poison(kEdgePoison);
    CHECK(person.GetInventory().GetItemCount(kEdgePoison) == 1);
    CHECK(f.listener->poisoned == told);
  }
}

TEST_CASE("A poison is refused where the game's word is not the pack's",
          "[WeaponMagic][espm]")
{
  EdgeFight f;
  f.Hold(kEdgeDagger);
  auto& person = f.Striker();
  SECTION("No such bottle")
  {
    f.Poison(kEdgePoison);
    CHECK_FALSE(f.PoisonOn());
  }
  SECTION("A potion is no poison")
  {
    person.AddItem(kEdgePotion, 1);
    f.Poison(kEdgePotion);
    CHECK_FALSE(f.PoisonOn());
    CHECK(person.GetInventory().GetItemCount(kEdgePotion) == 1);
  }
  SECTION("Another weapon than the one in hand, or the empty hand")
  {
    person.AddItem(kEdgePoison, 1);
    f.Poison(kEdgePoison, kEdgeFire);
    f.Poison(kEdgePoison, kEdgeDagger, true);
    CHECK_FALSE(f.PoisonOn());
    CHECK(person.GetInventory().GetItemCount(kEdgePoison) == 1);
  }
  SECTION("Drinking it does nothing: it goes on a blade")
  {
    person.AddItem(kEdgePoison, 1);
    CHECK_FALSE(person.OnEquip(kEdgePoison));
    CHECK(person.GetInventory().GetItemCount(kEdgePoison) == 1);
  }
}

TEST_CASE("A poison lands with the next blow, once", "[WeaponMagic][espm]")
{
  const float plain = PlainBlow();
  EdgeFight f;
  f.Hold(kEdgeDagger);
  auto& person = f.Striker();

  SECTION("Damage Health is whole: no magic resistance and no difficulty")
  {
    f.Target().SetGamemodeValueAdds(
      ActorCombatValues::AddsFromNames({ { "magicResist", 50 } }));
    person.AddItem(kEdgePoison, 1);
    f.Poison(kEdgePoison);
    f.Strike(kEdgeDagger);
    CHECK(f.Hurt() == Catch::Approx(plain + 15.f));
    CHECK_FALSE(f.PoisonOn());
    f.Strike(kEdgeDagger);
    CHECK(f.Hurt() == Catch::Approx(2.f * plain + 15.f));
  }
  SECTION("Resistance to poison takes its share")
  {
    f.Target().SetGamemodeValueAdds(
      ActorCombatValues::AddsFromNames({ { "poisonResist", 50 } }));
    person.AddItem(kEdgePoison, 1);
    f.Poison(kEdgePoison);
    f.Strike(kEdgeDagger);
    CHECK(f.Hurt() == Catch::Approx(plain + 7.5f));
  }
  SECTION("One somebody brewed")
  {
    const auto brew = Brew(kEdgePoisonEffect, 8.f);
    Inventory::ExtraData extra;
    extra.made = brew;
    extra.name = brew.name;
    const uint32_t id = Inventory::MadeBaseId(brew);
    person.AddItems({ Inventory::Entry(id, 1, extra) });
    f.Poison(id);
    CHECK(f.PoisonOn() == id);
    CHECK(person.GetInventory().GetItemCount(id) == 0);
    f.Strike(kEdgeDagger);
    CHECK(f.Hurt() == Catch::Approx(plain + 8.f));
    CHECK_FALSE(f.PoisonOn());
  }
  SECTION("One that lingers takes its health second by second")
  {
    person.AddItem(kEdgeLingers, 1);
    f.Poison(kEdgeLingers);
    f.Strike(kEdgeDagger);
    CHECK(f.Hurt() == Catch::Approx(plain));
    for (int second = 0; second < 12; ++second) {
      f.clock->Advance(1001ms);
    }
    CHECK(f.Hurt() == Catch::Approx(plain + 10.f));
  }
  SECTION("Damage Stamina")
  {
    person.AddItem(kEdgeTiring, 1);
    f.Poison(kEdgeTiring);
    f.Strike(kEdgeDagger);
    CHECK(f.Taken(espm::ActorValue::Stamina) == Catch::Approx(30.f));
  }
  SECTION("Paralysis asks the gamemode how long, as the spell does")
  {
    person.AddItem(kEdgeFreezing, 1);
    f.Poison(kEdgeFreezing);
    f.Strike(kEdgeDagger);
    CHECK(f.listener->holds.size() == 1);
    CHECK(f.Target().IsFrozen());
  }
  SECTION("Weakness to Fire, twice, is one weakness")
  {
    person.AddItem(kEdgeBurnsMore, 2);
    for (int i = 0; i < 2; ++i) {
      f.Poison(kEdgeBurnsMore);
      f.Strike(kEdgeDagger);
      CHECK(f.Target().GetHeldValueDelta(espm::ActorValue::FireResist) ==
            -40.f);
    }
  }
  SECTION("On an arrow, from the bow it was put on")
  {
    f.Hold(kEdgeBow);
    person.AddItem(kEdgePoison, 1);
    f.Poison(kEdgePoison, kEdgeBow);
    REQUIRE(f.PoisonOn(kEdgeBow) == kEdgePoison);
    f.Strike(kEdgeBow);
    REQUIRE(f.listener->told.size() == 2);
    CHECK(f.listener->told[1]["damage"].get<float>() == Catch::Approx(15.f));
    CHECK_FALSE(f.PoisonOn(kEdgeBow));
  }
}

TEST_CASE("A blow that is stopped wipes the poison off, a bash leaves it on",
          "[WeaponMagic][espm]")
{
  EdgeFight f;
  f.Hold(kEdgeDagger);
  f.Striker().AddItem(kEdgePoison, 1);
  f.Poison(kEdgePoison);
  SECTION("Stopped")
  {
    f.listener->stop = true;
    f.Strike(kEdgeDagger);
    CHECK(f.Hurt() == 0.f);
    CHECK_FALSE(f.PoisonOn());
  }
  SECTION("A bash")
  {
    f.Strike(kEdgeDagger, true);
    CHECK(f.PoisonOn() == kEdgePoison);
  }
}

TEST_CASE("Two daggers in hand: each has its own poison",
          "[WeaponMagic][espm]")
{
  EdgeFight f;
  auto& person = f.Striker();
  Inventory pack;
  pack.AddItem(kEdgeDagger, 2);
  pack.AddItem(kEdgePoison, 1);
  person.SetInventory(pack);
  Equipment eq;
  Inventory::ExtraData left;
  left.wornLeft = true;
  eq.inv.entries.push_back(Worn(kEdgeDagger));
  eq.inv.entries.push_back(Inventory::Entry(kEdgeDagger, 1, left));
  person.SetEquipment(eq);

  f.Poison(kEdgePoison, kEdgeDagger, true);
  const auto held = person.GetEquippedWeapon();
  REQUIRE(held[0]);
  REQUIRE(held[1]);
  CHECK(held[0]->poisonId == kEdgePoison);
  CHECK_FALSE(held[1]->poisonId);
  CHECK(person.GetInventory().GetItemCount(kEdgeDagger) == 2);
}

TEST_CASE("Magic on a worn piece is what the pack says it is", "[WeaponMagic]")
{
  Equipment eq;
  Inventory::ExtraData extra = MadeFire(500.f);
  extra.worn_ = true;
  Inventory pack;
  SECTION("Another strength under the same id is put right")
  {
    pack.AddItems({ Inventory::Entry(kEdgeDagger, 1, MadeFire(12.f)) });
    extra.enchantmentId = pack.entries[0].enchantmentId;
    eq.inv.entries.push_back(Inventory::Entry(kEdgeDagger, 1, extra));
    CHECK_FALSE(eq.TakeMagicFromPack(pack));
    CHECK(eq.inv.entries[0].madeEnchantment->effects[0].magnitude == 12.f);
  }
  SECTION("One the pack has not is left out")
  {
    pack.AddItem(kEdgeDagger, 1);
    eq.inv.entries.push_back(Inventory::Entry(kEdgeDagger, 1, extra));
    CHECK(eq.TakeMagicFromPack(pack));
    CHECK_FALSE(eq.inv.entries[0].madeEnchantment);
    CHECK_FALSE(eq.inv.entries[0].enchantmentId);
  }
  SECTION("So is a poison")
  {
    Inventory::ExtraData poisoned;
    poisoned.poisonId = kEdgePoison;
    poisoned.poisonCount = 99;
    pack.AddItem(kEdgeDagger, 1);
    eq.inv.entries.push_back(Inventory::Entry(kEdgeDagger, 1, poisoned));
    CHECK(eq.TakeMagicFromPack(pack));
    CHECK_FALSE(eq.inv.entries[0].poisonId);

    pack.entries[0].poisonId = kEdgePoison;
    pack.entries[0].poisonCount = 1;
    eq.inv.entries[0].poisonId = kEdgePoison;
    eq.inv.entries[0].poisonCount = 99;
    CHECK_FALSE(eq.TakeMagicFromPack(pack));
    CHECK(eq.inv.entries[0].poisonCount == 1);
  }
}

TEST_CASE("An enchanted weapon runs out by the game's own numbers",
          "[WeaponMagic][WeaponCharge][espm]")
{
  const float plain = PlainBlow();
  EdgeFight f;
  auto& world = f.p.worldState;

  SECTION("The game's cost, not the stale one its record stores")
  {
    const auto fire = WeaponCharge::Of(world, Inventory::Entry(kEdgeFire, 1));
    REQUIRE(fire);
    CHECK(fire->most == 500.f);
    CHECK(fire->cost == Catch::Approx(5.29f).margin(0.05f));
    CHECK(fire->left == fire->most);
    CHECK_FALSE(WeaponCharge::Of(world, Inventory::Entry(kEdgeDagger, 1)));
    CHECK_FALSE(WeaponCharge::Of(world, Inventory::Entry(kEdgeRazor, 1)));
  }
  SECTION("Each blow takes its cost, and their game is told what is left")
  {
    f.Hold(kEdgeFire);
    const auto fire = WeaponCharge::Of(world, Inventory::Entry(kEdgeFire, 1),
                                       &f.Striker());
    f.ChargeTold();
    f.Strike(kEdgeFire);
    REQUIRE(f.Left());
    CHECK(*f.Left() == Catch::Approx(500.f - fire->cost));
    f.Strike(kEdgeFire);
    CHECK(*f.Left() == Catch::Approx(500.f - 2.f * fire->cost));
    const auto told = f.ChargeTold();
    REQUIRE(told.size() == 2);
    CHECK(told[1]["weaponId"] == kEdgeFire);
    CHECK(told[1]["isLeft"] == false);
    CHECK(told[1]["charge"].get<float>() == Catch::Approx(*f.Left()));
  }
  SECTION("With too little left it is a plain weapon")
  {
    Inventory::ExtraData extra;
    extra.chargePercent = 2.f;
    f.Hold(kEdgeFire, extra);
    f.Strike(kEdgeFire);
    CHECK(f.Hurt() == Catch::Approx(plain));
    CHECK(f.Left() == 2.f);
  }
  SECTION("One somebody enchanted counts the charge they gave it")
  {
    f.Hold(kEdgeDagger, MadeFire(12.f));
    f.Strike(kEdgeDagger);
    REQUIRE(f.Left(kEdgeDagger));
    CHECK(*f.Left(kEdgeDagger) < 500.f);
  }
  SECTION("Skill in its school makes it last longer")
  {
    // Thornswood #10772. What one blow takes with this much Destruction, from
    // the record's enchantment and from one somebody made.
    const auto taken = [&](uint32_t weapon, Inventory::ExtraData extra,
                           float skill) {
      auto& striker = f.Striker();
      striker.SetGamemodeValueAdds({});
      const float own =
        ActorCombatValues::Get(striker, espm::ActorValue::Destruction);
      striker.SetGamemodeValueAdds(ActorCombatValues::AddsFromNames(
        { { "destruction", skill - own } }));
      f.Hold(weapon, extra);
      f.Strike(weapon);
      REQUIRE(f.Left(weapon));
      return 500.f - *f.Left(weapon);
    };
    const float record = taken(kEdgeFire, {}, 0.f);
    CHECK(record == Catch::Approx(5.29f).margin(0.05f));
    CHECK(taken(kEdgeFire, {}, 100.f) ==
          Catch::Approx(record * 0.5939f).epsilon(0.001));
    const float made = taken(kEdgeDagger, MadeFire(12.f), 0.f);
    CHECK(taken(kEdgeDagger, MadeFire(12.f), 100.f) ==
          Catch::Approx(made * 0.5939f).epsilon(0.001));
  }
  SECTION("A blow that lands nothing takes nothing")
  {
    f.Hold(kEdgeFire);
    f.listener->stop = true;
    f.Strike(kEdgeFire);
    f.Strike(kEdgeFire, true);
    CHECK_FALSE(f.Left());
  }
  SECTION("Another of the same in the pack stays full")
  {
    f.Hold(kEdgeFire);
    f.Striker().AddItem(kEdgeFire, 1);
    f.Strike(kEdgeFire);
    uint32_t full = 0, used = 0;
    for (const auto& e : f.Striker().GetInventory().entries) {
      if (e.baseId == kEdgeFire) {
        (e.chargePercent ? used : full) += e.count;
      }
    }
    CHECK(full == 1);
    CHECK(used == 1);
  }
  SECTION("Wear that renamed the pack's piece does not keep it full")
  {
    f.Hold(kEdgeFire);
    Inventory pack;
    Inventory::ExtraData worn;
    worn.name = "Iron Sword of Embers (90%)";
    pack.AddItems({ Inventory::Entry(kEdgeFire, 1, worn) });
    f.Striker().SetInventory(pack);
    f.Strike(kEdgeFire);
    CHECK(f.Left());
  }
}

TEST_CASE("A filled soul gem fills an enchanted weapon",
          "[WeaponMagic][WeaponCharge][espm]")
{
  EdgeFight f;
  auto& person = f.Striker();
  Inventory::ExtraData low;
  low.chargePercent = 100.f;

  SECTION("A petty soul puts back 250, and the gem is gone")
  {
    f.Hold(kEdgeFire, low);
    person.AddItem(kEdgePetty, 2);
    f.ChargeTold();
    f.Refill(kEdgePetty, 1);
    CHECK(f.Left() == 350.f);
    CHECK(person.GetInventory().GetItemCount(kEdgePetty) == 1);
    const auto told = f.ChargeTold();
    REQUIRE(told.size() == 1);
    CHECK(told[0]["charge"] == 350.f);
  }
  SECTION("More than it holds is a full weapon")
  {
    f.Hold(kEdgeFire, low);
    person.AddItem(kEdgeGrand, 1);
    f.Refill(kEdgeGrand, 5);
    CHECK_FALSE(f.Left());
    CHECK(person.GetInventory().GetItemCount(kEdgeGrand) == 0);
  }
  SECTION("Azura's Star is emptied and kept")
  {
    f.Hold(kEdgeFire, low);
    Inventory::ExtraData grand;
    grand.soul = 5;
    person.AddItems({ Inventory::Entry(kEdgeStar, 1, grand) });
    f.Refill(kEdgeStar, 5);
    CHECK_FALSE(f.Left());
    bool empty = false;
    for (const auto& e : person.GetInventory().entries) {
      empty = empty || (e.baseId == kEdgeStar && !e.soul);
    }
    CHECK(empty);
  }
  SECTION("One in the pack, told from its like by its charge")
  {
    f.Hold(kEdgeDagger);
    Inventory::ExtraData lower;
    lower.chargePercent = 20.f;
    person.AddItems({ Inventory::Entry(kEdgeFire, 1, low),
                      Inventory::Entry(kEdgeFire, 1, lower) });
    person.AddItem(kEdgePetty, 1);
    f.Refill(kEdgePetty, 1, kEdgeFire, false, 23.f);
    std::vector<float> left;
    for (const auto& e : person.GetInventory().entries) {
      if (e.baseId == kEdgeFire) {
        left.push_back(e.chargePercent.value_or(-1.f));
      }
    }
    std::sort(left.begin(), left.end());
    CHECK(left == std::vector<float>{ 100.f, 270.f });
  }
  SECTION("Refused, with nothing spent")
  {
    person.AddItem(kEdgePetty, 1);
    // Full.
    f.Hold(kEdgeFire);
    person.AddItem(kEdgePetty, 1);
    f.Refill(kEdgePetty, 1);
    // Not the soul the gem holds, and no such gem.
    f.Hold(kEdgeFire, low);
    person.AddItem(kEdgePetty, 1);
    f.Refill(kEdgePetty, 5);
    f.Refill(kEdgeGrand, 5);
    // Not the weapon in hand, and one that never runs out.
    f.Refill(kEdgePetty, 1, kEdgeDagger);
    CHECK(f.Left() == 100.f);
    CHECK(person.GetInventory().GetItemCount(kEdgePetty) == 1);
  }
}

TEST_CASE("The server's count of a weapon's charge stands",
          "[WeaponMagic][WeaponCharge]")
{
  Inventory::ExtraData used;
  used.chargePercent = 40.f;
  Inventory pack;
  pack.AddItems(
    { Inventory::Entry(kEdgeFire, 1), Inventory::Entry(kEdgeFire, 1, used) });

  SECTION("An equip the game reports with another charge")
  {
    Equipment eq;
    Inventory::ExtraData reported;
    reported.worn_ = true;
    reported.chargePercent = 55.f;
    eq.inv.entries.push_back(Inventory::Entry(kEdgeFire, 1, reported));
    CHECK(eq.TakeChargeFromPack(pack) ==
          std::vector<Inventory::Worn>{ Inventory::Worn::Right });
    CHECK(eq.inv.entries[0].chargePercent == 40.f);
    CHECK(eq.TakeChargeFromPack(pack).empty());
  }
  SECTION("A move names the stack nearest to what the game has left")
  {
    Inventory::ExtraData asked;
    asked.chargePercent = 55.f;
    CHECK(pack.MatchClientStack(Inventory::Entry(kEdgeFire, 1, asked))
            .chargePercent == 40.f);
    CHECK_FALSE(
      pack.MatchClientStack(Inventory::Entry(kEdgeFire, 1)).chargePercent);
  }
}
