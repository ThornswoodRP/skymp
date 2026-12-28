#include "ActionListener.h"
#include "ActorCombatValues.h"
#include "AttackTimingsForTests.h"
#include "HitMessage.h"
#include "RefillWeaponMessage.h"
#include "SpellCastMessage.h"
#include "TestUtils.hpp"
#include "UpdateEquipmentMessage.h"
#include "formulas/TES5DamageFormula.h"
#include <algorithm>
#include <catch2/catch_all.hpp>
#include <chrono>
#include <memory>
#include <optional>
#include <string>
#include <vector>

// Thornswood #10579. A staff's cast takes its cost off the staff's charge, by
// the count an enchanted weapon has (WeaponCharge). Until this nobody counted
// it and a staff cast for ever.

PartOne& GetPartOne();

namespace {
using namespace std::chrono_literals;

constexpr uint32_t kRodPerson = 0xff000d20;
constexpr uint32_t kRodTarget = 0xff000d21;
constexpr uint32_t kRodNeighbour = 0xff000d22;

constexpr uint32_t kRodFirebolt = 0x4c6ca;     // Staff of Firebolts, 1000
constexpr uint32_t kRodFireboltCast = 0x4c6cb; // its enchantment, 25 fire
constexpr uint32_t kRodFlames = 0x4dee0;       // Staff of Flames, 500
constexpr uint32_t kRodDagger = 0x1397e;
constexpr uint32_t kRodPetty = 0x2e4e3; // Filled petty soul gem

class RodListener : public FakeListener
{
public:
  bool OnMpApiEvent(const GameModeEvent& event) override
  {
    casts += std::string(event.GetName()) == "onSpellCast" ? 1 : 0;
    return true;
  }
  int casts = 0;
};

struct RodFight
{
  RodFight()
    : p(GetPartOne())
    , listener(std::make_shared<RodListener>())
  {
    p.SetDamageFormula(
      std::make_unique<TES5DamageFormula>(DamageFormulaWithoutCriticals()));
    p.AddListener(listener);
    DoConnect(p, 0);
    p.CreateActor(kRodPerson, { 0, 0, 0 }, 0, 0x3c);
    GiveStoredAppearance(Person(), NordAppearance());
    p.SetUserActor(0, kRodPerson);
    DoConnect(p, 1);
    p.CreateActor(kRodNeighbour, { 0, 50, 0 }, 0, 0x3c);
    GiveStoredAppearance(p.worldState.GetFormAt<MpActor>(kRodNeighbour),
                         NordAppearance());
    p.SetUserActor(1, kRodNeighbour);
    p.CreateActor(kRodTarget, { 0, 100, 0 }, 0, 0x3c);
    Skill(0.f);
    clock.emplace(p.worldState);
  }

  ~RodFight()
  {
    for (const uint32_t id : { kRodPerson, kRodTarget, kRodNeighbour }) {
      p.DestroyActor(id);
    }
    DoDisconnect(p, 0);
    DoDisconnect(p, 1);
    auto& ls = p.worldState.listeners;
    ls.erase(std::remove(ls.begin(), ls.end(), listener), ls.end());
  }

  MpActor& Person() { return p.worldState.GetFormAt<MpActor>(kRodPerson); }

  // Their Destruction, the school of both staves.
  void Skill(float level)
  {
    Person().SetGamemodeValueAdds({});
    const float own =
      ActorCombatValues::Get(Person(), espm::ActorValue::Destruction);
    Person().SetGamemodeValueAdds(ActorCombatValues::AddsFromNames(
      { { "destruction", level - own } }));
  }

  static Inventory::Entry Held(uint32_t staff, bool isLeft,
                               std::optional<float> charge)
  {
    Inventory::ExtraData extra;
    extra.chargePercent = charge;
    (isLeft ? extra.wornLeft : extra.worn_) = true;
    return Inventory::Entry(staff, 1, extra);
  }

  void Hold(uint32_t staff, std::optional<float> charge = std::nullopt)
  {
    Inventory::ExtraData extra;
    extra.chargePercent = charge;
    Inventory pack;
    pack.AddItems({ Inventory::Entry(staff, 1, extra) });
    pack.AddItem(kRodDagger, 1);
    Person().SetInventory(pack);
    Equipment eq;
    eq.inv.entries.push_back(Held(staff, false, charge));
    Person().SetEquipment(eq);
  }

  uint32_t CastOf(uint32_t staff)
  {
    const auto lookup =
      p.worldState.GetEspm().GetBrowser().LookupById(staff);
    return lookup.ToGlobalId(
      espm::GetData<espm::WEAP>(staff, &p.worldState).enchantmentFormId);
  }

  void Cast(uint32_t staff, bool isLeft = false, bool stop = false)
  {
    SpellCastMessage cast;
    cast.data.caster = 0x14;
    cast.data.target = 0;
    cast.data.spell = CastOf(staff);
    cast.data.castingSource = isLeft ? 0 : 1;
    cast.data.interruptCast = stop;
    RawMessageData raw{};
    raw.userId = 0;
    p.GetActionListener().OnSpellCast(raw, cast);
  }

  // Their game says the staff's cast hit the target. Answers what the target
  // lost by it, as a share of its health.
  float Hit(uint32_t staff)
  {
    const float before = Health();
    RawMessageData raw{};
    raw.userId = 0;
    HitMessage hit;
    hit.data.aggressor = 0x14;
    hit.data.target = kRodTarget;
    hit.data.source = CastOf(staff);
    p.GetActionListener().OnHit(raw, hit);
    return before - Health();
  }

  float Health()
  {
    return p.worldState.GetFormAt<MpActor>(kRodTarget)
      .GetChangeForm()
      .actorValues.healthPercentage;
  }

  // What the staff in that hand has left. None is full.
  std::optional<float> Left(bool isLeft = false)
  {
    const auto held = Person().GetEquippedWeapon()[isLeft ? 0 : 1];
    REQUIRE(held);
    const auto& pack = Person().GetInventory().entries;
    CHECK(std::any_of(pack.begin(), pack.end(), [&](const auto& e) {
      return e.baseId == held->baseId &&
        e.chargePercent == held->chargePercent;
    }));
    return held->chargePercent;
  }

  // The charges their own game was told of, and the casts the neighbour's was,
  // since the last look.
  struct Told
  {
    std::vector<nlohmann::json> charges;
    int casts = 0;
  };
  Told Heard()
  {
    Told res;
    for (const auto& m : p.Messages()) {
      if (m.userId == 0 && m.j.contains("charge")) {
        res.charges.push_back(m.j);
      }
      res.casts += m.userId == 1 && m.j["t"] == MsgType::SpellCast ? 1 : 0;
    }
    p.Messages().clear();
    return res;
  }

  PartOne& p;
  std::shared_ptr<RodListener> listener;
  std::optional<TestTimerClock> clock;
};

// What one bolt takes from a full staff.
float RodBoltCost(float skill)
{
  RodFight f;
  f.Skill(skill);
  f.Hold(kRodFirebolt);
  f.Cast(kRodFirebolt);
  REQUIRE(f.Left());
  return 1000.f - *f.Left();
}

// What a second of flames takes from a full staff.
float RodFlamesCost()
{
  RodFight f;
  f.Hold(kRodFlames);
  f.Cast(kRodFlames);
  f.clock->Advance(1000ms);
  REQUIRE(f.Left());
  return 500.f - *f.Left();
}
}

TEST_CASE("A staff's cast costs the game's own numbers", "[StaffCharge][espm]")
{
  // The Creation Kit shows 41 and 14, rounded down, for somebody unskilled.
  const float bolt = RodBoltCost(0.f);
  CHECK(bolt > 41.f);
  CHECK(bolt < 42.f);
  const float second = RodFlamesCost();
  CHECK(second > 14.f);
  CHECK(second < 15.f);
  // A master of Destruction gets about 1.7 times the casts.
  CHECK(RodBoltCost(100.f) == Catch::Approx(bolt * 0.5939f).epsilon(0.001));
}

TEST_CASE("Each cast takes its cost off the staff, and an empty one casts "
          "nothing",
          "[StaffCharge][espm]")
{
  const float cost = RodBoltCost(0.f);
  RodFight f;

  SECTION("Cast after cast, and their game is told what is left")
  {
    f.Hold(kRodFirebolt);
    f.Heard();
    f.Cast(kRodFirebolt);
    f.Cast(kRodFirebolt);
    REQUIRE(f.Left());
    CHECK(*f.Left() == Catch::Approx(1000.f - 2.f * cost));
    const auto heard = f.Heard();
    CHECK(heard.casts == 2);
    REQUIRE(heard.charges.size() == 2);
    CHECK(heard.charges[1]["weaponId"] == kRodFirebolt);
    CHECK(heard.charges[1]["isLeft"] == false);
    CHECK(heard.charges[1]["charge"].get<float>() ==
          Catch::Approx(*f.Left()));
  }
  SECTION("The last one it has charge for still lands, and once")
  {
    f.Hold(kRodFirebolt, cost + 1.f);
    f.Cast(kRodFirebolt);
    CHECK(f.Hit(kRodFirebolt) > 0.f);
    CHECK(f.Hit(kRodFirebolt) == 0.f);
  }
  SECTION("Too little left casts nothing and hurts nobody")
  {
    f.Hold(kRodFirebolt, cost - 1.f);
    f.Heard();
    f.listener->casts = 0;
    f.Cast(kRodFirebolt);
    CHECK(f.listener->casts == 0);
    CHECK(f.Hit(kRodFirebolt) == 0.f);
    CHECK(f.Left() == cost - 1.f);
    const auto heard = f.Heard();
    CHECK(heard.casts == 0);
    CHECK(heard.charges.size() == 1);
  }
  SECTION("A hit no cast went before does nothing")
  {
    f.Hold(kRodFirebolt);
    CHECK(f.Hit(kRodFirebolt) == 0.f);
    CHECK_FALSE(f.Left());
  }
}

TEST_CASE("A stream takes its cost for as long as it is held",
          "[StaffCharge][espm]")
{
  const float second = RodFlamesCost();
  RodFight f;

  SECTION("To the moment it is let go, and no longer")
  {
    f.Hold(kRodFlames);
    f.Cast(kRodFlames);
    f.clock->Advance(1000ms);
    f.Cast(kRodFlames); // The game says it again while it goes on.
    f.clock->Advance(1000ms);
    f.clock->Advance(500ms);
    f.Cast(kRodFlames, false, true);
    REQUIRE(f.Left());
    CHECK(*f.Left() == Catch::Approx(500.f - 2.5f * second).margin(0.01f));
    const auto left = f.Left();
    f.clock->Advance(5000ms);
    CHECK(f.Left() == left);
  }
  SECTION("It ends when the staff is empty")
  {
    f.Hold(kRodFlames, 1.5f * second);
    f.Cast(kRodFlames);
    CHECK(f.Hit(kRodFlames) > 0.f);
    f.clock->Advance(1000ms);
    CHECK(f.Person().IsStreamingSpell(1, f.CastOf(kRodFlames)));
    f.clock->Advance(501ms);
    CHECK(f.Left() == 0.f);
    CHECK_FALSE(f.Person().IsStreamingSpell(1, f.CastOf(kRodFlames)));
    f.clock->Advance(60s);
    CHECK(f.Hit(kRodFlames) == 0.f);
    f.Heard();
    f.Cast(kRodFlames);
    CHECK(f.Heard().casts == 0);
  }
  SECTION("It ends when the staff is put away, which pays for what it cast")
  {
    f.Hold(kRodFlames);
    f.Cast(kRodFlames);
    f.clock->Advance(500ms);
    UpdateEquipmentMessage away;
    away.idx = f.Person().GetIdx();
    away.data.inv.entries.push_back(Worn(kRodDagger));
    RawMessageData raw{};
    raw.userId = 0;
    f.p.GetActionListener().OnUpdateEquipment(raw, away);
    CHECK_FALSE(f.Person().IsStreamingSpell(1, f.CastOf(kRodFlames)));
    std::optional<float> left;
    for (const auto& e : f.Person().GetInventory().entries) {
      if (e.baseId == kRodFlames) {
        left = e.chargePercent;
      }
    }
    REQUIRE(left);
    CHECK(*left == Catch::Approx(500.f - 0.5f * second).margin(0.01f));
  }
}

TEST_CASE("A filled soul gem fills a staff as it does a weapon",
          "[StaffCharge][espm]")
{
  RodFight f;
  f.Hold(kRodFirebolt, 100.f);
  f.Person().AddItem(kRodPetty, 2);
  f.Heard();
  RawMessageData raw{};
  raw.userId = 0;
  RefillWeaponMessage msg;
  msg.gemId = kRodPetty;
  msg.soul = 1;
  msg.weaponId = kRodFirebolt;
  msg.isWorn = true;
  f.p.GetActionListener().OnRefillWeapon(raw, msg);
  CHECK(f.Left() == 350.f);
  CHECK(f.Person().GetInventory().GetItemCount(kRodPetty) == 1);
  const auto heard = f.Heard();
  REQUIRE(heard.charges.size() == 1);
  CHECK(heard.charges[0]["charge"] == 350.f);
}

TEST_CASE("Two staves of a kind: each hand counts its own",
          "[StaffCharge][espm]")
{
  const float cost = RodBoltCost(0.f);
  RodFight f;
  Inventory pack;
  pack.AddItem(kRodFirebolt, 2);
  f.Person().SetInventory(pack);
  Equipment eq;
  eq.inv.entries.push_back(RodFight::Held(kRodFirebolt, false, std::nullopt));
  eq.inv.entries.push_back(RodFight::Held(kRodFirebolt, true, std::nullopt));
  f.Person().SetEquipment(eq);

  f.Cast(kRodFirebolt, true);
  REQUIRE(f.Left(true));
  CHECK(*f.Left(true) == Catch::Approx(1000.f - cost));
  CHECK_FALSE(f.Left(false));

  f.Cast(kRodFirebolt, false);
  f.Cast(kRodFirebolt, false);
  REQUIRE(f.Left(false));
  CHECK(*f.Left(false) == Catch::Approx(1000.f - 2.f * cost));
  CHECK(*f.Left(true) == Catch::Approx(1000.f - cost));
  CHECK(f.Person().GetInventory().GetItemCount(kRodFirebolt) == 2);
}
