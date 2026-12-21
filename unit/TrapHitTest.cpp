#include "MsgType.h"
#include "TestUtils.hpp"
#include <catch2/catch_all.hpp>
#include <nlohmann/json.hpp>

#include "MpActor.h"
#include "MpObjectReference.h"
#include "gamemode_events/GameModeEvent.h"
#include "script_classes/PapyrusObjectReference.h"

#include <algorithm>
#include <string>
#include <vector>

PartOne& GetPartOne();

// THORNSWOOD (Thornswood #8991). A trap hurts only through its TrapHitBase
// script, which answers OnTrapHitStart with
// akTarget.ProcessTrapHit(self, damage, ...). The event comes from the
// game's physics on the person's own screen (TrapHit message), and the
// server had no ProcessTrapHit, so Bleak Falls Barrow's axes went through
// people without a scratch.
namespace trap_hit_test {

// The Papyrus events each form heard, as the gamemode is told of them.
class TrapEvents : public PartOneListener
{
public:
  void OnConnect(Networking::UserId) override {}
  void OnDisconnect(Networking::UserId) override {}
  void OnCustomPacket(Networking::UserId,
                      const simdjson::dom::element&) override
  {
  }
  bool OnMpApiEvent(const GameModeEvent& event) override
  {
    const std::string name = event.GetName();
    if (name.rfind("onPapyrusEvent:OnTrap", 0) == 0) {
      auto arr = nlohmann::json::parse(event.GetArgumentsJsonArray());
      heard.push_back({ arr[0].get<uint32_t>(),
                        name.substr(std::string("onPapyrusEvent:").size()) });
    }
    return true;
  }

  std::vector<std::pair<uint32_t, std::string>> heard;
};

TEST_CASE("ProcessTrapHit takes the trap's damage from the person",
          "[Papyrus][ObjectReference][8991]")
{
  auto& p = GetPartOne();
  DoConnect(p, 0);
  p.CreateActor(0xff000000, { 0, 0, 0 }, 0, 0x3c);
  p.SetUserActor(0, 0xff000000);
  auto& actor = p.worldState.GetFormAt<MpActor>(0xff000000);
  ActorValues full;
  full.healthPercentage = 1.f;
  full.staminaPercentage = 1.f;
  full.magickaPercentage = 1.f;
  actor.SetPercentages(full);
  const float maxHealth = actor.GetMaximumValues().health;
  REQUIRE(maxHealth > 50.f);

  auto trap = std::make_unique<MpObjectReference>(
    LocationalData{ { 0, 100, 0 }, {}, FormDesc::Tamriel() },
    p.CreateFormCallbacks(), 0, "ACTI");
  p.worldState.AddForm(std::move(trap), 0xff00c001);
  auto& trapRef = p.worldState.GetFormAt<MpObjectReference>(0xff00c001);

  PapyrusObjectReference papyrus;
  papyrus.ProcessTrapHit(actor.ToVarValue(),
                         { trapRef.ToVarValue(), VarValue(25.0),
                           VarValue(static_cast<int32_t>(0)), VarValue(0.0),
                           VarValue(0.0), VarValue(0.0), VarValue(0.0),
                           VarValue(0.0), VarValue(0.0),
                           VarValue(static_cast<int32_t>(0)), VarValue(0.0) });
  CHECK(actor.GetChangeForm().actorValues.healthPercentage ==
        Catch::Approx(1.f - 25.f / maxHealth).margin(0.001));

  // Nothing is taken for no damage, and a reference that is no actor takes
  // nothing.
  papyrus.ProcessTrapHit(actor.ToVarValue(),
                         { trapRef.ToVarValue(), VarValue(0.0) });
  CHECK(actor.GetChangeForm().actorValues.healthPercentage ==
        Catch::Approx(1.f - 25.f / maxHealth).margin(0.001));
  CHECK_NOTHROW(papyrus.ProcessTrapHit(
    trapRef.ToVarValue(), { trapRef.ToVarValue(), VarValue(25.0) }));

  p.worldState.DestroyForm(0xff00c001);
  p.DestroyActor(0xff000000);
  DoDisconnect(p, 0);
}

TEST_CASE("A trap hit is taken only from a trap near the person",
          "[PartOne][8991]")
{
  auto& p = GetPartOne();
  DoConnect(p, 0);
  p.CreateActor(0xff000000, { 0, 0, 0 }, 0, 0x3c);
  p.SetUserActor(0, 0xff000000);

  auto trap = std::make_unique<MpObjectReference>(
    LocationalData{ { 0, 100, 0 }, {}, FormDesc::Tamriel() },
    p.CreateFormCallbacks(), 0, "ACTI");
  p.worldState.AddForm(std::move(trap), 0xff00c002);
  auto& trapRef = p.worldState.GetFormAt<MpObjectReference>(0xff00c002);
  trapRef.ForceSubscriptionsUpdate();
  auto& actor = p.worldState.GetFormAt<MpActor>(0xff000000);
  const auto& listeners = trapRef.GetActorListeners();
  REQUIRE(std::find(listeners.begin(), listeners.end(), &actor) !=
          listeners.end());

  auto events = std::make_shared<TrapEvents>();
  p.AddListener(events);

  auto hit = [&](uint32_t trapId, uint32_t kind) {
    DoMessage(p, 0,
              nlohmann::json{ { "t", MsgType::TrapHit },
                              { "trapId", trapId },
                              { "kind", kind } });
  };
  using Heard = std::vector<std::pair<uint32_t, std::string>>;
  // Near: the touch starts, goes on and ends.
  hit(0xff00c002, 2);
  hit(0xff00c002, 0);
  hit(0xff00c002, 1);
  CHECK(events->heard ==
        Heard{ { 0xff00c002, "OnTrapHitStart" },
               { 0xff00c002, "OnTrapHit" },
               { 0xff00c002, "OnTrapHitStop" } });

  // A trap that is not there, and a kind that is no trap hit, are not heard.
  events->heard.clear();
  hit(0xff00c0ff, 2);
  hit(0xff00c002, 7);
  CHECK(events->heard.empty());

  // A trap far from the person is not heard either.
  actor.SetPos({ 200000, 200000, 0 });
  p.worldState.Tick();
  REQUIRE(std::find(listeners.begin(), listeners.end(), &actor) ==
          listeners.end());
  hit(0xff00c002, 2);
  CHECK(events->heard.empty());

  p.worldState.DestroyForm(0xff00c002);
  p.DestroyActor(0xff000000);
  DoDisconnect(p, 0);
}
}
