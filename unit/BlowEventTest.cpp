// Thornswood #10527 and #10530. The engine asks onBlow what a hit takes once
// it has worked it out and before the target loses anything (BlowEvent.h).
#include "gamemode_events/BlowEvent.h"
#include "ActionListener.h"
#include "HitMods.h"
#include "TestUtils.hpp"
#include <algorithm>
#include <catch2/catch_all.hpp>
#include <chrono>
#include <functional>
#include <limits>
#include <string>
#include <vector>

PartOne& GetPartOne();

namespace {
constexpr uint32_t kBlowStriker = 0xff000b00;
constexpr uint32_t kBlowTarget = 0xff000b01;
constexpr uint32_t kBlowDagger = 0x1397e; // Iron Dagger, 4 damage
constexpr uint32_t kBlowBow = 0x13985;    // Long Bow
constexpr uint32_t kBlowArrow = 0x1397d;  // Iron Arrow
constexpr uint32_t kBlowFlames = 0x12fcd;

// Stands in for a gamemode's onBlow: keeps what each call was told, and runs
// what a test wants done inside it.
class BlowListener : public FakeListener
{
public:
  explicit BlowListener(WorldState& worldState_)
    : worldState(worldState_)
  {
  }

  bool OnMpApiEvent(const GameModeEvent& event) override
  {
    const std::string name = event.GetName();
    names.push_back(name);
    if (name == "onBlow") {
      told.push_back(nlohmann::json::parse(event.GetArgumentsJsonArray()));
      auto blow =
        dynamic_cast<BlowEvent*>(worldState.currentGameModeEventsStack.back());
      REQUIRE(blow);
      if (act) {
        act(*blow);
      }
    }
    return true;
  }

  std::vector<std::string> names;
  std::vector<nlohmann::json> told;
  std::function<void(BlowEvent&)> act;

private:
  WorldState& worldState;
};

// A person with a dagger in front of another who faces them.
struct BlowFixture
{
  BlowFixture()
    : p(GetPartOne())
  {
    p.SetDamageFormula(
      std::make_unique<TES5DamageFormula>(DamageFormulaWithoutCriticals()));
    listener = std::make_shared<BlowListener>(p.worldState);
    p.AddListener(listener);
    DoConnect(p, 0);
    p.CreateActor(kBlowStriker, { 0, 40, 0 }, 180, 0x3c);
    p.CreateActor(kBlowTarget, { 0, 0, 0 }, 0, 0x3c);
    p.SetUserActor(0, kBlowStriker);
    Target().SetEquipment(Equipment());
    Hold({ kBlowDagger });
    p.Messages().clear();
    listener->names.clear();
  }

  ~BlowFixture()
  {
    for (const uint32_t id : { kBlowStriker, kBlowTarget }) {
      if (p.worldState.LookupFormById(id)) {
        p.DestroyActor(id);
      }
    }
    DoDisconnect(p, 0);
    auto& ls = p.worldState.listeners;
    ls.erase(std::remove(ls.begin(), ls.end(), listener), ls.end());
  }

  MpActor& Striker() { return p.worldState.GetFormAt<MpActor>(kBlowStriker); }
  MpActor& Target() { return p.worldState.GetFormAt<MpActor>(kBlowTarget); }
  ActorValues Values() { return Target().GetChangeForm().actorValues; }
  float Most() { return Target().GetMaximumValues().health; }

  // A block that has been up for a while, so an ordinary one.
  void HoldBlock()
  {
    const auto now = std::chrono::system_clock::now();
    p.worldState.SetTimerClock([now] { return now - std::chrono::seconds(5); });
    Target().SetIsBlockActive(true);
    p.worldState.SetTimerClock({});
  }

  void Hold(const std::vector<uint32_t>& items)
  {
    Equipment eq;
    for (const uint32_t item : items) {
      Striker().AddItem(item, 1);
      eq.inv.entries.push_back(Worn(item));
    }
    Striker().SetEquipment(eq);
  }

  // One hit, long after the last.
  void Strike(uint32_t source = kBlowDagger)
  {
    Striker().SetLastHitTime(kBlowTarget,
                             std::chrono::steady_clock::now() -
                               std::chrono::seconds(10));
    RawMessageData raw;
    raw.userId = 0;
    HitMessage hit;
    hit.data.aggressor = 0x14;
    hit.data.target = kBlowTarget;
    hit.data.source = source;
    p.GetActionListener().OnHit(raw, hit);
  }

  PartOne& p;
  std::shared_ptr<BlowListener> listener;
};

// Iron Dagger 4, the Player record's One-Handed 20 (1.1), Expert between two
// people.
constexpr float kBlowDaggerDamage = 4.4f * 0.75f;
}

TEST_CASE("onBlow is told what a blow takes, before it is taken", "[Blow]")
{
  BlowFixture f;
  float healthInside = 0.f;
  f.listener->act = [&](BlowEvent& blow) {
    healthInside = f.Values().healthPercentage;
    CHECK(blow.GetTargetId() == kBlowTarget);
  };
  f.Strike();

  REQUIRE(f.listener->told.size() == 1);
  const auto& args = f.listener->told[0];
  REQUIRE(args.size() == 4);
  CHECK(args[0] == kBlowTarget);
  CHECK(args[1] == kBlowStriker);
  CHECK(args[2] == kBlowDagger);
  CHECK(args[3]["damage"].get<float>() == Catch::Approx(kBlowDaggerDamage));
  CHECK(args[3]["stopped"] == 0.f);
  CHECK(args[3]["health"].get<float>() == Catch::Approx(f.Most()));
  CHECK(args[3]["blocked"] == false);
  CHECK(args[3]["power"] == false);
  CHECK(args[3]["bash"] == false);
  CHECK(args[3]["sneak"] == false);
  CHECK(args[3]["spell"] == false);
  CHECK(args[3]["gallop"] == false);
  CHECK(healthInside == 1.f);
  // A listener that writes nothing changes nothing.
  CHECK(f.Values().healthPercentage ==
        Catch::Approx(1.f - kBlowDaggerDamage / f.Most()));
}

TEST_CASE("onBlow is told the stamina the swing began with", "[Blow]")
{
  BlowFixture f;
  const float most = f.Striker().GetMaximumValues().stamina;
  REQUIRE(most > 0.f);
  const auto stamina = [&](float share) {
    auto values = f.Striker().GetChangeForm().actorValues;
    values.staminaPercentage = share;
    f.Striker().SetPercentages(values);
  };
  const auto animate = [&](const char* name) {
    // The bytes it goes on to neighbours as.
    static uint8_t relayed[] = { Networking::MinPacketId, '{', '}' };
    RawMessageData raw;
    raw.userId = 0;
    raw.unparsed = relayed;
    raw.unparsedLength = std::size(relayed);
    UpdateAnimationMessage message;
    message.idx = f.Striker().GetIdx();
    message.data.animEventName = name;
    message.data.numChanges = 1;
    f.p.GetActionListener().OnUpdateAnimation(raw, message);
  };
  const auto told = [&] {
    f.listener->told.clear();
    f.Strike();
    REQUIRE(f.listener->told.size() == 1);
    return f.listener->told[0][3]["stamina"].get<float>();
  };

  stamina(0.5f);
  CHECK(told() == Catch::Approx(most * 0.5f));

  // The power attack takes the last of it before it lands.
  animate("attackPowerStartForward");
  stamina(0.f);
  CHECK(told() == Catch::Approx(most * 0.5f));

  // The next swing begins with nothing.
  animate("AttackStartH2HRight");
  CHECK(told() == 0.f);

  // Nothing else is a swing.
  stamina(1.f);
  animate("blockStart");
  animate("attackStop");
  animate("blockStop");
  CHECK(told() == 0.f);
}

TEST_CASE("onBlow is told what a block kept off, from the same blow", "[Blow]")
{
  BlowFixture f;
  f.HoldBlock();
  // Block 20 and no shield: 1.3 x the dagger's 4 x 0.2% + 0.3.
  const float blockedPart = 0.3104f;
  const auto before = f.p.worldState.GetCombatRuleOverrides();
  auto rules = before;
  SECTION("At the server's own difficulty")
  {
  }
  SECTION("A staff rule on people's damage counts in both")
  {
    rules.playerToPlayer = 50.f;
  }
  f.p.worldState.SetCombatRuleOverrides(rules);
  const float all = kBlowDaggerDamage * rules.playerToPlayer / 100.f;
  f.Strike();
  f.p.worldState.SetCombatRuleOverrides(before);

  REQUIRE(f.listener->told.size() == 1);
  const auto& blow = f.listener->told[0][3];
  CHECK(blow["blocked"] == true);
  CHECK(blow["stopped"].get<float>() == Catch::Approx(all * blockedPart));
  CHECK(blow["damage"].get<float>() ==
        Catch::Approx(all * (1.f - blockedPart)));
}

TEST_CASE("onBlow hears of a shot a block stops whole", "[Blow]")
{
  BlowFixture f;
  f.Hold({ kBlowBow, kBlowArrow });
  f.Target().SetEquipment([] {
    Equipment eq;
    eq.inv.entries.push_back(Worn(0x12eb6)); // Iron Shield
    return eq;
  }());
  f.Target().SetGamemodeHitMods(
    HitMods::FromNames({ { "blockStopsShots", 1 } }));
  f.HoldBlock();
  f.Strike(kBlowBow);

  REQUIRE(f.listener->told.size() == 1);
  CHECK(f.listener->told[0][3]["damage"] == 0.f);
  CHECK(f.listener->told[0][3]["stopped"].get<float>() > 0.f);
  CHECK(f.Values().healthPercentage == 1.f);
}

TEST_CASE("What onBlow writes is what lands, the last blow included", "[Blow]")
{
  BlowFixture f;
  const float share = kBlowDaggerDamage / f.Most();

  SECTION("A fifth less keeps somebody standing the whole blow would kill")
  {
    f.Target().SetPercentages({ share * 0.9f, 1.f, 1.f });
    f.listener->act = [](BlowEvent& blow) {
      REQUIRE(blow.SetDamage(blow.GetDamage() * 0.8f));
    };
    f.Strike();
    CHECK_FALSE(f.Target().IsDead());
    CHECK(f.Values().healthPercentage == Catch::Approx(share * 0.1f));
    CHECK(std::count(f.listener->names.begin(), f.listener->names.end(),
                     "onDying") == 0);
  }
  SECTION("Half more kills somebody the blow would leave standing")
  {
    f.Target().SetPercentages({ share * 1.2f, 1.f, 1.f });
    f.listener->act = [](BlowEvent& blow) {
      REQUIRE(blow.SetDamage(blow.GetDamage() * 1.5f));
    };
    f.Strike();
    CHECK(f.Target().IsDead());
    // The engine's own write, so the death is the striker's.
    CHECK(std::count(f.listener->names.begin(), f.listener->names.end(),
                     "onDying") == 1);
  }
  SECTION("Nothing lands")
  {
    f.listener->act = [](BlowEvent& blow) { REQUIRE(blow.SetDamage(0.f)); };
    f.Strike();
    CHECK(f.Values().healthPercentage == 1.f);
  }
  SECTION("Only a number of points is taken")
  {
    f.listener->act = [](BlowEvent& blow) {
      CHECK_FALSE(blow.SetDamage(-1.f));
      CHECK_FALSE(blow.SetDamage(std::numeric_limits<float>::infinity()));
      CHECK_FALSE(blow.SetDamage(std::numeric_limits<float>::quiet_NaN()));
    };
    f.Strike();
    CHECK(f.Values().healthPercentage == Catch::Approx(1.f - share));
  }
}

TEST_CASE("Stamina taken inside onBlow stays taken", "[Blow]")
{
  BlowFixture f;
  f.listener->act = [&](BlowEvent&) {
    auto values = f.Values();
    values.staminaPercentage = 0.25f;
    f.Target().NetSetPercentages(values, nullptr, std::nullopt);
  };
  f.Strike();
  CHECK(f.Values().staminaPercentage == 0.25f);
  CHECK(f.Values().healthPercentage ==
        Catch::Approx(1.f - kBlowDaggerDamage / f.Most()));
}

TEST_CASE("A blow whose striker or target onBlow takes away does nothing",
          "[Blow]")
{
  BlowFixture f;
  SECTION("The target")
  {
    f.listener->act = [&](BlowEvent&) { f.p.DestroyActor(kBlowTarget); };
    f.Strike();
    REQUIRE(f.listener->told.size() == 1);
    CHECK_FALSE(f.p.worldState.LookupFormById(kBlowTarget));
  }
  SECTION("The striker")
  {
    f.listener->act = [&](BlowEvent&) { f.p.DestroyActor(kBlowStriker); };
    f.Strike();
    REQUIRE(f.listener->told.size() == 1);
    CHECK(f.Values().healthPercentage == 1.f);
  }
}

TEST_CASE("onBlow is asked about a spell's hit, and not about a refused blow",
          "[Blow]")
{
  BlowFixture f;
  SECTION("A spell")
  {
    f.p.worldState.equipmentSpellCheckEnabled = false;
    Equipment eq;
    eq.leftSpell = kBlowFlames;
    f.Striker().SetEquipment(eq);
    f.listener->act = [](BlowEvent& blow) { blow.SetDamage(1.f); };
    f.Strike(kBlowFlames);
    REQUIRE(f.listener->told.size() == 1);
    CHECK(f.listener->told[0][2] == kBlowFlames);
    CHECK(f.listener->told[0][3]["spell"] == true);
    CHECK(f.listener->told[0][3]["damage"].get<float>() > 1.f);
    CHECK(f.Values().healthPercentage == Catch::Approx(1.f - 1.f / f.Most()));
  }
  SECTION("A second blow too soon after the first")
  {
    f.Strike();
    RawMessageData raw;
    raw.userId = 0;
    HitMessage hit;
    hit.data.aggressor = 0x14;
    hit.data.target = kBlowTarget;
    hit.data.source = kBlowDagger;
    f.p.GetActionListener().OnHit(raw, hit);
    CHECK(f.listener->told.size() == 1);
  }
}

TEST_CASE("A block raised just in time stops everything, and onBlow says so",
          "[Blow]")
{
  BlowFixture f;
  auto now = std::chrono::system_clock::now();
  f.p.worldState.SetTimerClock([&now] { return now; });
  f.Target().SetIsBlockActive(false);
  now += std::chrono::seconds(5);
  f.Target().SetIsBlockActive(true);

  SECTION("In time")
  {
    now += std::chrono::milliseconds(200);
    f.Strike();
    REQUIRE(f.listener->told.size() == 1);
    const auto& blow = f.listener->told[0][3];
    CHECK(blow["blocked"] == true);
    CHECK(blow["perfect"] == true);
    CHECK(blow["damage"] == 0.f);
    CHECK(blow["stopped"].get<float>() == Catch::Approx(kBlowDaggerDamage));
    CHECK(f.Values().healthPercentage == 1.f);
  }
  SECTION("Held for longer it is an ordinary block")
  {
    now += std::chrono::milliseconds(400);
    f.Strike();
    REQUIRE(f.listener->told.size() == 1);
    const auto& blow = f.listener->told[0][3];
    CHECK(blow["blocked"] == true);
    CHECK(blow["perfect"] == false);
    CHECK(blow["damage"].get<float>() > 0.f);
  }
  SECTION("A weapon raised in time stops no arrow")
  {
    f.Hold({ kBlowBow, kBlowArrow });
    now += std::chrono::milliseconds(200);
    f.Strike(kBlowBow);
    REQUIRE(f.listener->told.size() == 1);
    CHECK(f.listener->told[0][3]["perfect"] == false);
    CHECK(f.listener->told[0][3]["damage"].get<float>() > 0.f);
  }
  f.Target().SetIsBlockActive(false);
  f.p.worldState.SetTimerClock({});
}
