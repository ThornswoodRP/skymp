#include "MsgType.h"
#include "ServerState.h"
#include "TestUtils.hpp"
#include <catch2/catch_all.hpp>
#include <nlohmann/json.hpp>

PartOne& GetPartOne();

TEST_CASE(
  "trapwallwood (54b15) in BleakFalls shouldn't be activatable by actors",
  "[ActivateParentTest]")
{
  PartOne& p = GetPartOne();

  p.worldState.npcSettings["Skyrim.esm"].spawnInInterior = true;
  p.worldState.npcEnabled = true;

  auto& trapWallWood = p.worldState.GetFormAt<MpObjectReference>(0x54b15);

  // Bandit will try to activate trapwallwood
  uint32_t actorId = 0x39fe4;
  auto& bandit = p.worldState.GetFormAt<MpActor>(actorId);
  bandit.SetPos(trapWallWood.GetPos());

  REQUIRE_THROWS_WITH(trapWallWood.Activate(bandit),
                      "Only activation parents can activate this object");
}
namespace {
class MyListener : public PartOneListener
{
public:
  void OnConnect(Networking::UserId userId) {}
  void OnDisconnect(Networking::UserId userId) {}
  void OnCustomPacket(Networking::UserId userId,
                      const simdjson::dom::element& content)
  {
  }
  bool OnMpApiEvent(const GameModeEvent& event)
  {
    if (event.GetName() == std::string("onActivate")) {
      auto arr = nlohmann::json::parse(event.GetArgumentsJsonArray());
      uint32_t formId = arr[0].get<uint32_t>();
      numActivates[formId]++;
    }
    return true;
  }

  std::map<uint32_t, uint32_t> numActivates;
};
}

TEST_CASE("trapwallwood (54b15) in BleakFalls should be activatable by "
          "activation parents",
          "[ActivateParentTest]")
{
  PartOne& p = GetPartOne();

  auto listener = std::make_shared<MyListener>();
  p.AddListener(listener);

  p.worldState.npcSettings["Skyrim.esm"].spawnInInterior = true;
  p.worldState.npcEnabled = true;

  auto& trapWallWood = p.worldState.GetFormAt<MpObjectReference>(0x54b15);
  auto& plate = p.worldState.GetFormAt<MpObjectReference>(0x567f2);

  auto activationParents =
    espm::GetData<espm::REFR>(0x54b15, &p.worldState).activationParents;
  REQUIRE(activationParents.size() == 1);
  REQUIRE(activationParents[0].refrId == plate.GetFormId());
  REQUIRE(activationParents[0].delay == 0);

  REQUIRE(listener->numActivates[trapWallWood.GetFormId()] == 0);
  REQUIRE(listener->numActivates[plate.GetFormId()] == 0);

  plate.Activate(plate);

  REQUIRE(listener->numActivates[trapWallWood.GetFormId()] == 0);
  REQUIRE(listener->numActivates[plate.GetFormId()] == 1);

  p.Tick(); // tick timers, child activations are deferred

  REQUIRE(listener->numActivates[trapWallWood.GetFormId()] == 1);
  REQUIRE(listener->numActivates[plate.GetFormId()] == 1);
}

TEST_CASE("Shroud Hearth's scripted marker receives its trigger activation",
          "[ActivateParentTest][espm][8771]")
{
  PartOne& p = GetPartOne();
  constexpr uint32_t trigger = 0x6f850;
  constexpr uint32_t marker = 0x6f851;
  constexpr uint32_t secondTrigger = 0x6f84f;
  constexpr uint32_t unrelatedStaticMarker = 0x8c3f0; // Harmugstahl

  auto listener = std::make_shared<MyListener>();
  p.AddListener(listener);
  auto& triggerRef = p.worldState.GetFormAt<MpObjectReference>(trigger);
  auto& secondTriggerRef =
    p.worldState.GetFormAt<MpObjectReference>(secondTrigger);
  const auto& form = p.worldState.LookupFormById(marker);

  REQUIRE(form);
  REQUIRE(form->AsObjectReference());
  CHECK(form->AsObjectReference()->GetBaseId() == 0x3b); // XMarker
  CHECK_FALSE(p.worldState.LookupFormById(unrelatedStaticMarker));

  REQUIRE_THROWS_WITH(form->AsObjectReference()->Activate(secondTriggerRef),
                      "This static can be activated only by its authored parent");

  triggerRef.Activate(triggerRef);
  CHECK(listener->numActivates[marker] == 0);
  p.Tick();
  CHECK(listener->numActivates[marker] == 1);
}

TEST_CASE("Shroud Hearth's second trigger only detects contact while enabled",
          "[ActivateParentTest][espm][8792]")
{
  PartOne& p = GetPartOne();
  auto& trigger = p.worldState.GetFormAt<MpObjectReference>(0x6f84f);
  const auto center = trigger.GetPos();

  REQUIRE(trigger.HasPrimitive());
  REQUIRE(trigger.IsPointInsidePrimitive(center));

  trigger.Disable();
  CHECK(trigger.HasPrimitive());
  CHECK_FALSE(trigger.IsPointInsidePrimitive(center));

  trigger.Enable();
  CHECK(trigger.IsPointInsidePrimitive(center));
}
