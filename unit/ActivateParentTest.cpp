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

// Thornswood #8771. A place on a static that carries a script and names what
// activates it. The server skipped the static, so the press reached nobody.
TEST_CASE("A scripted static receives its parent's activation",
          "[ActivateParentTest][espm][8771]")
{
  PartOne& p = GetPartOne();
  // Shroud Hearth's toggle marker and its trigger box, the puzzle marker of
  // Harmugstahl and one of its four levers, a gear of the elevator between
  // Mzinchaleft and Blackreach and its button.
  const auto [parent, child, base] =
    GENERATE(std::make_tuple(0x6f850u, 0x6f851u, 0x3bu),
             std::make_tuple(0x5f86eu, 0x8c3f0u, 0x3bu),
             std::make_tuple(0xf8138u, 0xf812du, 0x8e815u));
  CAPTURE(parent, child);

  // The gear turns a moment after its button: its record says how long.
  auto now = std::chrono::system_clock::now();
  p.worldState.SetTimerClock([&] { return now; });

  auto listener = std::make_shared<MyListener>();
  p.AddListener(listener);
  auto& parentRef = p.worldState.GetFormAt<MpObjectReference>(parent);
  const auto& form = p.worldState.LookupFormById(child);
  REQUIRE(form);
  REQUIRE(form->AsObjectReference());
  CHECK(form->AsObjectReference()->GetBaseId() == base);

  parentRef.Activate(parentRef);
  CHECK(listener->numActivates[child] == 0);
  now += std::chrono::seconds(1);
  p.Tick();
  CHECK(listener->numActivates[child] == 1);
  p.worldState.SetTimerClock({});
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
