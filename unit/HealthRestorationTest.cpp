#include "ActionListener.h"
#include "OnEquipMessage.h"
#include "TestFormIds.h"
#include "TestUtils.hpp"
#include "gamemode_events/EatItemEvent.h"
#include <algorithm>
#include <catch2/catch_all.hpp>
#include <chrono>

PartOne& GetPartOne();

TEST_CASE("Potions restore health", "[Restoration]")
{
  using namespace std::chrono_literals;
  PartOne& p = GetPartOne();
  DoConnect(p, 0);
  p.CreateActor(0xff000000, { 0, 0, 0 }, 0, 0x3c);
  p.SetUserActor(0, 0xff000000);

  auto& ac = p.worldState.GetFormAt<MpActor>(0xff000000);
  auto past = std::chrono::steady_clock::now() - 10s;
  ac.SetLastAttributesPercentagesUpdate(past);
  ac.AddItem(0x3EAE3, 1);
  // 0x3EAE3 restores 100 hp
  ac.SetPercentages({ 0.1f, 0.f, 0.f });

  RawMessageData rawMsgData;
  rawMsgData.userId = 0;

  OnEquipMessage msg;
  msg.baseId = 0x3EAE3;
  p.GetActionListener().OnEquip(rawMsgData, msg);

  std::chrono::duration<float> timeDuration =
    ac.GetLastAttributesPercentagesUpdate() - std::chrono::steady_clock::now();

  REQUIRE(ac.GetChangeForm().actorValues.healthPercentage == 1.0f);
  REQUIRE(timeDuration.count() < 1.f);

  p.DestroyActor(0xff000000);
  DoDisconnect(p, 0);
}

namespace {
// Thornswood #1382: stands in for a gamemode's onEatItem handler setting
// eatItemScale, which reaches the event the same way (the events stack).
class ScaleEatListener : public FakeListener
{
public:
  ScaleEatListener(WorldState& worldState_, float scale_)
    : worldState(worldState_)
    , scale(scale_)
  {
  }

  bool OnMpApiEvent(const GameModeEvent& event) override
  {
    if (std::string(event.GetName()) == "onEatItem") {
      auto& stack = worldState.currentGameModeEventsStack;
      if (!stack.empty()) {
        if (auto eat = dynamic_cast<EatItemEvent*>(stack.back())) {
          eat->SetEffectScale(scale);
        }
      }
    }
    return true;
  }

private:
  WorldState& worldState;
  float scale = 1.f;
};

float DrinkAtScale(float scale)
{
  using namespace std::chrono_literals;
  PartOne& p = GetPartOne();
  auto listener = std::make_shared<ScaleEatListener>(p.worldState, scale);
  p.AddListener(listener);
  DoConnect(p, 0);
  p.CreateActor(0xff000000, { 0, 0, 0 }, 0, 0x3c);
  p.SetUserActor(0, 0xff000000);

  auto& ac = p.worldState.GetFormAt<MpActor>(0xff000000);
  ac.SetLastAttributesPercentagesUpdate(std::chrono::steady_clock::now() -
                                        10s);
  ac.AddItem(0x3EAE3, 1);
  ac.SetPercentages({ 0.1f, 0.f, 0.f });

  RawMessageData rawMsgData;
  rawMsgData.userId = 0;
  OnEquipMessage msg;
  msg.baseId = 0x3EAE3;
  p.GetActionListener().OnEquip(rawMsgData, msg);

  float health = ac.GetChangeForm().actorValues.healthPercentage;

  p.DestroyActor(0xff000000);
  DoDisconnect(p, 0);
  auto& ls = p.worldState.listeners;
  ls.erase(std::remove(ls.begin(), ls.end(), listener), ls.end());
  return health;
}
}

TEST_CASE("An onEatItem listener scales a potion before it lands",
          "[Restoration]")
{
  // 0x3EAE3 restores 100 hp, which fills an actor at 10%.
  float full = DrinkAtScale(1.f);
  float part = DrinkAtScale(0.1f); // 10 hp: above where it started, short of full
  float none = DrinkAtScale(0.f);

  REQUIRE(full == 1.0f);
  REQUIRE(part > 0.1f);
  REQUIRE(part < full);
  REQUIRE(none == 0.1f);
}

TEST_CASE("Eating a potion off a stack that differs only in its name takes "
          "it, plain stack first (Thornswood #3163)",
          "[Restoration]")
{
  using namespace std::chrono_literals;
  PartOne& p = GetPartOne();
  DoConnect(p, 0);
  p.CreateActor(0xff000000, { 0, 0, 0 }, 0, 0x3c);
  p.SetUserActor(0, 0xff000000);

  auto& ac = p.worldState.GetFormAt<MpActor>(0xff000000);
  ac.SetLastAttributesPercentagesUpdate(std::chrono::steady_clock::now() -
                                        10s);
  Inventory::ExtraData extra;
  extra.name = "Potion (3 days left)";
  ac.AddItems({ Inventory::Entry(0x3EAE3, 2, extra) });
  ac.SetPercentages({ 0.1f, 0.f, 0.f });

  RawMessageData rawMsgData;
  rawMsgData.userId = 0;
  OnEquipMessage msg;
  msg.baseId = 0x3EAE3;
  p.GetActionListener().OnEquip(rawMsgData, msg);

  // Until this the plain removal threw after the potion had landed, and the
  // server kept both.
  REQUIRE(ac.GetChangeForm().actorValues.healthPercentage == 1.0f);
  REQUIRE(ac.GetInventory().GetItemCount(0x3EAE3) == 1);

  ac.AddItem(0x3EAE3, 1);
  p.GetActionListener().OnEquip(rawMsgData, msg);
  // The actor's record gives it an outfit too, so only the potion's own
  // entries are looked at.
  std::vector<Inventory::Entry> potions;
  for (auto& entry : ac.GetInventory().entries) {
    if (entry.baseId == 0x3EAE3) {
      potions.push_back(entry);
    }
  }
  REQUIRE(potions.size() == 1);
  REQUIRE(potions[0] == Inventory::Entry(0x3EAE3, 1, extra));

  p.DestroyActor(0xff000000);
  DoDisconnect(p, 0);
}

namespace {
// Thornswood #1383: counts onEatItem.
class EatSeenListener : public FakeListener
{
public:
  bool OnMpApiEvent(const GameModeEvent& event) override
  {
    if (std::string(event.GetName()) == "onEatItem") {
      ++seen;
      args = event.GetArgumentsJsonArray();
    }
    return true;
  }

  int seen = 0;
  std::string args;
};
}

// Thornswood #1383. A brewed bottle is drunk by fork #78 (Thornswood #1649):
// the pack holds it by its contents and MpActor::OnEquipMade takes one and
// raises onEatItem once. Equipping any other runtime form, such as a piece
// enchanted at a bench (the recipeless craft keeps the client's runtime id),
// is not a drink: nothing is eaten and nothing is taken.
TEST_CASE("A runtime form that is not a brewed bottle is neither drunk nor "
          "taken when equipped",
          "[Restoration]")
{
  using namespace std::chrono_literals;
  PartOne& p = GetPartOne();
  auto listener = std::make_shared<EatSeenListener>();
  p.AddListener(listener);
  DoConnect(p, 0);
  p.CreateActor(0xff000000, { 0, 0, 0 }, 0, 0x3c);
  p.SetUserActor(0, 0xff000000);

  auto& ac = p.worldState.GetFormAt<MpActor>(0xff000000);
  ac.SetLastAttributesPercentagesUpdate(std::chrono::steady_clock::now() -
                                        10s);
  constexpr uint32_t kEnchanted = 0xff000123; // a runtime form, not a brew
  ac.AddItem(kEnchanted, 1);
  ac.SetPercentages({ 0.5f, 0.f, 0.f });

  RawMessageData rawMsgData;
  rawMsgData.userId = 0;
  OnEquipMessage msg;
  msg.baseId = kEnchanted;
  p.GetActionListener().OnEquip(rawMsgData, msg);

  REQUIRE(listener->seen == 0);
  REQUIRE(ac.GetInventory().GetItemCount(kEnchanted) == 1);
  REQUIRE(ac.GetChangeForm().actorValues.healthPercentage == 0.5f);

  // A runtime id the pack does not hold is not drunk either.
  msg.baseId = 0xff000456;
  p.GetActionListener().OnEquip(rawMsgData, msg);
  REQUIRE(listener->seen == 0);

  p.DestroyActor(0xff000000);
  DoDisconnect(p, 0);
  auto& ls = p.worldState.listeners;
  ls.erase(std::remove(ls.begin(), ls.end(), listener), ls.end());
}

namespace {
// Thornswood #8378: eats one of an ingredient off a fresh actor at the given
// health and answers its health afterwards.
float EatIngredientAt(uint32_t ingredient, float health)
{
  using namespace std::chrono_literals;
  PartOne& p = GetPartOne();
  // Thornswood #8391: an effect with a duration lands over it, on the
  // effect timers, so the test moves their clock through it.
  auto time = std::chrono::system_clock::now();
  p.worldState.SetTimerClock([&] { return time; });
  DoConnect(p, 0);
  p.CreateActor(0xff000000, { 0, 0, 0 }, 0, 0x3c);
  p.SetUserActor(0, 0xff000000);

  auto& ac = p.worldState.GetFormAt<MpActor>(0xff000000);
  ac.SetLastAttributesPercentagesUpdate(std::chrono::steady_clock::now() -
                                        10s);
  ac.AddItem(ingredient, 1);
  ac.SetPercentages({ health, 0.f, 0.f });

  RawMessageData rawMsgData;
  rawMsgData.userId = 0;
  OnEquipMessage msg;
  msg.baseId = ingredient;
  p.GetActionListener().OnEquip(rawMsgData, msg);

  REQUIRE(ac.GetInventory().GetItemCount(ingredient) == 0);
  for (int second = 0; second < 120; ++second) {
    time += 1s;
    p.worldState.Tick();
  }
  float after = ac.GetChangeForm().actorValues.healthPercentage;

  p.DestroyActor(0xff000000);
  DoDisconnect(p, 0);
  p.worldState.SetTimerClock({});
  return after;
}
}

// Thornswood #8378. The server applied a potion's effects but never an
// ingredient's (EatItemEvent left the line commented out), so eating one did
// nothing there and its effect's scripts never ran. The game gives the eater
// the ingredient's first effect only.
TEST_CASE("Eating an ingredient applies its first effect on the server",
          "[Restoration]")
{
  // MountainFlower01Blue: Restore Health, Fortify Conjuration, Fortify
  // Health, Damage Magicka Regen.
  constexpr uint32_t kBlueMountainFlower = 0x77e1c;
  REQUIRE(EatIngredientAt(kBlueMountainFlower, 0.1f) > 0.1f);

  // Mushroom04 (Imp Stool): Damage Health, Lingering Damage Health,
  // Paralysis, Restore Health. Its first effect is detrimental and takes
  // health away; before #8378 a health effect could only restore it. It
  // has a duration, so since #8391 it takes it over that time (measured in
  // this pull request's own build: nothing had gone at once).
  constexpr uint32_t kImpStool = 0x4da23;
  REQUIRE(EatIngredientAt(kImpStool, 0.5f) < 0.5f);
}

namespace {
// Thornswood #8391: an actor on a clock the test moves, at half health.
struct ValueOverTimeActor
{
  explicit ValueOverTimeActor(PartOne& p_)
    : p(p_)
  {
    p.worldState.SetTimerClock([this] { return time; });
    DoConnect(p, 0);
    p.CreateActor(0xff000000, { 0, 0, 0 }, 0, 0x3c);
    p.SetUserActor(0, 0xff000000);
    actor = &p.worldState.GetFormAt<MpActor>(0xff000000);
    actor->SetPercentages({ 0.5f, 1.f, 1.f });
    maxHealth = actor->GetMaximumValues().health;
  }

  ~ValueOverTimeActor()
  {
    p.DestroyActor(0xff000000);
    DoDisconnect(p, 0);
    p.worldState.SetTimerClock({});
  }

  void Apply(uint32_t effectId, float magnitude, uint32_t duration)
  {
    std::vector<espm::Effects::Effect> effects(1);
    effects[0].effectId = effectId;
    effects[0].magnitude = magnitude;
    effects[0].duration = duration;
    actor->ApplyMagicEffects(effects);
  }

  void Wait(std::chrono::seconds seconds)
  {
    time += seconds;
    p.worldState.Tick();
  }

  float Health() const
  {
    return actor->GetChangeForm().actorValues.healthPercentage;
  }

  PartOne& p;
  std::chrono::system_clock::time_point time =
    std::chrono::system_clock::now();
  MpActor* actor = nullptr;
  float maxHealth = 0.f;
};
}

// Thornswood #8391. The game applies a Value Modifier effect with a
// duration as its magnitude every second for that duration; the server
// applied the magnitude once, at once, whatever the duration.
TEST_CASE("A health effect with a duration lands its magnitude every second "
          "of it",
          "[Restoration]")
{
  using Catch::Matchers::WithinAbs;
  using namespace std::chrono_literals;
  ValueOverTimeActor t(GetPartOne());
  REQUIRE(t.maxHealth > 0.f);

  // Restore Health, 2 points a second for 3 seconds.
  t.Apply(kRestoreHealth, 2.f, 3);
  REQUIRE(t.Health() == 0.5f); // nothing lands at once
  for (int second = 1; second <= 3; ++second) {
    t.Wait(1s);
    REQUIRE_THAT(t.Health(),
                 WithinAbs(0.5f + 2.f * second / t.maxHealth, 1e-5));
  }
  const float restored = t.Health();
  t.Wait(1s);
  t.Wait(10s);
  REQUIRE(t.Health() == restored); // and nothing after its duration

  // Damage Health (detrimental) the same way, 1 point a second for 2.
  t.Apply(kDamageHealth, 1.f, 2);
  REQUIRE(t.Health() == restored);
  t.Wait(1s);
  REQUIRE_THAT(t.Health(), WithinAbs(restored - 1.f / t.maxHealth, 1e-5));
  t.Wait(1s);
  REQUIRE_THAT(t.Health(), WithinAbs(restored - 2.f / t.maxHealth, 1e-5));
  t.Wait(1s);
  REQUIRE_THAT(t.Health(), WithinAbs(restored - 2.f / t.maxHealth, 1e-5));

  // Two at once each land in full.
  const float before = t.Health();
  t.Apply(kRestoreHealth, 1.f, 2);
  t.Apply(kRestoreHealth, 3.f, 1);
  t.Wait(1s);
  REQUIRE_THAT(t.Health(), WithinAbs(before + 4.f / t.maxHealth, 1e-5));
  t.Wait(1s);
  REQUIRE_THAT(t.Health(), WithinAbs(before + 5.f / t.maxHealth, 1e-5));

  // With no duration it still lands at once.
  const float instant = t.Health();
  t.Apply(kRestoreHealth, 2.f, 0);
  REQUIRE_THAT(t.Health(), WithinAbs(instant + 2.f / t.maxHealth, 1e-5));
}

TEST_CASE("Death ends a health effect with a duration", "[Restoration]")
{
  using namespace std::chrono_literals;
  ValueOverTimeActor t(GetPartOne());

  // Enough damage a second to kill in the first, for 5 seconds.
  t.Apply(kDamageHealth, t.maxHealth, 5);
  t.Wait(1s);
  REQUIRE(t.actor->IsDead());

  // Back on its feet, nothing of the effect is left to land.
  t.actor->Respawn(false);
  REQUIRE_FALSE(t.actor->IsDead());
  const float respawned = t.Health();
  REQUIRE(respawned > 0.f);
  for (int second = 0; second < 5; ++second) {
    t.Wait(1s);
  }
  REQUIRE(t.Health() == respawned);
  REQUIRE_FALSE(t.actor->IsDead());
}

// Thornswood #8408. A Peak Value Modifier effect (Fortify Health) moves the
// maximum, and the value with it, for its duration and gives it back; the
// server healed by its magnitude once and gave nothing back.
TEST_CASE("Fortify Health raises maximum and health for its duration only",
          "[Restoration]")
{
  using Catch::Matchers::WithinAbs;
  using namespace std::chrono_literals;
  ValueOverTimeActor t(GetPartOne());
  const float base = t.maxHealth;
  const float health = 0.5f * base;

  // AlchFortifyHealth: Peak Value Modifier, Recover.
  t.Apply(kFortifyHealth, 20.f, 3);
  REQUIRE_THAT(t.actor->GetMaximumValues().health,
               WithinAbs(base + 20.f, 1e-3));
  REQUIRE_THAT(t.Health(), WithinAbs((health + 20.f) / (base + 20.f), 1e-5));

  t.Wait(2s);
  REQUIRE_THAT(t.actor->GetMaximumValues().health,
               WithinAbs(base + 20.f, 1e-3));
  t.Wait(1s);
  REQUIRE_THAT(t.actor->GetMaximumValues().health, WithinAbs(base, 1e-3));
  REQUIRE_THAT(t.Health(), WithinAbs(0.5f, 1e-5));

  // With no duration it is over as soon as it starts.
  t.Apply(kFortifyHealth, 20.f, 0);
  REQUIRE_THAT(t.actor->GetMaximumValues().health, WithinAbs(base, 1e-3));
  REQUIRE_THAT(t.Health(), WithinAbs(0.5f, 1e-5));

  // Death ends it.
  t.Apply(kFortifyHealth, 20.f, 30);
  REQUIRE_THAT(t.actor->GetMaximumValues().health,
               WithinAbs(base + 20.f, 1e-3));
  t.actor->Kill();
  REQUIRE(t.actor->IsDead());
  REQUIRE_THAT(t.actor->GetMaximumValues().health, WithinAbs(base, 1e-3));
  t.actor->Respawn(false);
  t.Wait(30s);
  REQUIRE_THAT(t.actor->GetMaximumValues().health, WithinAbs(base, 1e-3));
}
