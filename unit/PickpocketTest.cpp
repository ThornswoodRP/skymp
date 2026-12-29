// Thornswood #6622. Pickpocketing is between people only (Patrick, 26 Nov
// 2026): a sneaking person's press on another person opens that person's
// pack in Skyrim's steal window, and the window takes only what the mark
// carries and does not wear. A press on an NPC, or by somebody who is not
// sneaking, opens nothing.
#include "TestUtils.hpp"
#include <catch2/catch_all.hpp>
#include <limits>
#include <optional>

#include "Messages.h"
#include "TestFormIds.h"
#include "gamemode_events/GameModeEvent.h"
#include <algorithm>

PartOne& GetPartOne();

using Catch::Matchers::ContainsSubstring;

namespace {
constexpr uint32_t kThief = 0xff000b10;
constexpr uint32_t kMark = 0xff000b11;
constexpr uint32_t kPickpocketNpc = 0xff000b12;
// WoodElfMalePreset10: an NPC_ record that is not the Player record.
constexpr uint32_t kNpcBase = 0x10abac;

bool OpenedFor(PartOne& p, uint32_t target)
{
  for (auto& m : p.Messages()) {
    if (m.userId == 0 && m.j["t"] == MsgType::OpenContainer &&
        m.j["target"] == target) {
      return true;
    }
  }
  return false;
}

struct People
{
  PartOne& p;
  MpActor& thief;
  MpActor& mark;
};

People TwoPeople()
{
  PartOne& p = GetPartOne();
  DoConnect(p, 0);
  p.CreateActor(kThief, { 0, 0, 0 }, 0, 0x3c, 1);
  p.SetUserActor(0, kThief);
  p.CreateActor(kMark, { 100, 0, 0 }, 0, 0x3c, 2);
  auto& thief = p.worldState.GetFormAt<MpActor>(kThief);
  auto& mark = p.worldState.GetFormAt<MpActor>(kMark);
  thief.RemoveAllItems();
  mark.RemoveAllItems();
  mark.AddItem(kGold, 10);
  p.Messages().clear();
  return { p, thief, mark };
}

void Done(People& w)
{
  DoDisconnect(w.p, 0);
  w.p.DestroyActor(kThief);
  w.p.DestroyActor(kMark);
}

void Sneak(MpActor& actor, bool sneaking)
{
  actor.SetAnimationVariableBool(AnimationVariableBool::kVariable_IsSneaking,
                                 sneaking);
}

class RobberyListener : public FakeListener
{
public:
  explicit RobberyListener(const People& w)
    : people(w)
  {}

  bool OnMpApiEvent(const GameModeEvent& event) override
  {
    const std::string name = event.GetName();
    if (name == "onTakeItem") {
      return permit;
    }
    if (name == "onRobberyCompleted") {
      arguments.push_back(nlohmann::json::parse(event.GetArgumentsJsonArray()));
      takenWhenNotified = people.thief.GetInventory().GetItemCount(kGold);
      leftWhenNotified = people.mark.GetInventory().GetItemCount(kGold);
    }
    return true;
  }

  const People& people;
  bool permit = false;
  uint32_t takenWhenNotified = 0;
  uint32_t leftWhenNotified = 0;
  std::vector<nlohmann::json> arguments;
};

struct ObservedRobbery
{
  ObservedRobbery()
    : people(TwoPeople())
    , receipt(std::make_shared<RobberyListener>(people))
  {
    people.p.AddListener(receipt);
  }

  ~ObservedRobbery()
  {
    auto& listeners = people.p.worldState.listeners;
    listeners.erase(std::remove(listeners.begin(), listeners.end(), receipt),
                    listeners.end());
    Done(people);
  }

  People people;
  std::shared_ptr<RobberyListener> receipt;
};
}

TEST_CASE("Pickpocketing needs two people, a sneak and reach",
          "[Thornswood6622][espm]")
{
  auto w = TwoPeople();
  REQUIRE(w.thief.IsCreatedAsPlayer());
  REQUIRE(w.mark.IsCreatedAsPlayer());

  REQUIRE_FALSE(MpActor::MayPickpocket(w.thief, w.mark));
  Sneak(w.thief, true);
  REQUIRE(MpActor::MayPickpocket(w.thief, w.mark));
  REQUIRE_FALSE(MpActor::MayPickpocket(w.thief, w.thief));
  w.thief.SetPropertyValueDump("thornswoodCharacter", R"({"unlocks":{}})", false, false);
  REQUIRE_FALSE(MpActor::MayPickpocket(w.thief, w.mark));
  w.thief.SetPropertyValueDump("thornswoodCharacter", R"({"unlocks":{"rob":2}})", false, false);
  REQUIRE(MpActor::MayPickpocket(w.thief, w.mark));

  w.thief.SetPos({ 1000, 0, 0 });
  REQUIRE_FALSE(MpActor::MayPickpocket(w.thief, w.mark));
  w.thief.SetPos({ 0, 0, 0 });
  REQUIRE(MpActor::MayPickpocket(w.thief, w.mark));

  Done(w);
}

TEST_CASE("Only a deliberate robbery action opens a player's pack",
          "[Thornswood6622][espm]")
{
  auto w = TwoPeople();
  const auto press = [&](std::optional<bool> robbery) {
    nlohmann::json data = { { "caster", 0x14 }, { "target", kMark },
                            { "isSecondActivation", false } };
    if (robbery.has_value()) data["robbery"] = robbery.value();
    w.p.Messages().clear();
    DoMessage(w.p, 0, nlohmann::json{ { "t", MsgType::Activate },
                                    { "data", data } });
    return OpenedFor(w.p, kMark);
  };
  Sneak(w.thief, true);
  REQUIRE_FALSE(press(false));
  Sneak(w.thief, false);
  REQUIRE_FALSE(press(true));
  Sneak(w.thief, true);
  w.thief.SetPos({ 1000, 0, 0 });
  REQUIRE_FALSE(press(true));
  w.thief.SetPos({ 0, 0, 0 });
  REQUIRE(press(true));
  Done(w);
}

TEST_CASE("A sneaking person's press opens another person's pack",
          "[Thornswood6622][espm]")
{
  auto w = TwoPeople();

  // Not sneaking: the press opens nothing, and nothing can be taken.
  w.mark.Activate(w.thief);
  REQUIRE_FALSE(OpenedFor(w.p, kMark));
  REQUIRE_THROWS_WITH(w.mark.TakeItem(w.thief, { kGold, 1 }),
                      ContainsSubstring("doesn't occupy"));

  Sneak(w.thief, true);
  w.p.Messages().clear();
  w.mark.Activate(w.thief);
  REQUIRE(OpenedFor(w.p, kMark));
  // A mark who is up opens in the steal window (Thornswood #9546).
  for (auto& m : w.p.Messages()) {
    if (m.j["t"] == MsgType::OpenContainer) {
      REQUIRE_FALSE(m.j.contains("plainPack"));
    }
  }

  // The mark's pack went to the thief before the window opened.
  bool packSent = false;
  for (auto& m : w.p.Messages()) {
    if (m.userId == 0 && m.j["t"] == MsgType::UpdateProperty &&
        m.j["propName"] == "inventory" && m.j["idx"] == w.mark.GetIdx()) {
      packSent = true;
    }
  }
  REQUIRE(packSent);

  w.mark.TakeItem(w.thief, { kGold, 3 });
  REQUIRE(w.thief.GetInventory().GetItemCount(kGold) == 3);
  REQUIRE(w.mark.GetInventory().GetItemCount(kGold) == 7);

  // The window closed: no more takes.
  w.mark.Activate(w.thief, false, true);
  REQUIRE_THROWS_WITH(w.mark.TakeItem(w.thief, { kGold, 1 }),
                      ContainsSubstring("doesn't occupy"));

  Done(w);
}

TEST_CASE("The count a pickpocket can take does not wrap",
          "[Thornswood6622][Thornswood8355][espm]")
{
  // Thornswood #8355. Two full stacks of gold that differ in their name:
  // their sum passes 4294967295, and it was read wrapped.
  auto w = TwoPeople();
  constexpr auto kMost = std::numeric_limits<uint32_t>::max();
  Inventory::Entry named(kGold, kMost);
  named.name = "Old Coins";
  w.mark.SetInventory(Inventory().AddItems({ { kGold, kMost }, named }));
  REQUIRE(w.mark.GetUnwornCount(kGold) == 2ull * kMost);
  Done(w);
}

TEST_CASE("A pickpocket takes nothing the mark wears",
          "[Thornswood6622][espm]")
{
  auto w = TwoPeople();
  w.mark.SetInventory(Inventory().AddItems({ { kGold, 10 }, Worn(kSword) }));
  Equipment eq;
  eq.inv.AddItems({ Worn(kSword) });
  eq.numChanges = 1;
  w.mark.SetEquipment(eq);
  REQUIRE(w.mark.GetUnwornCount(kSword) == 0);
  REQUIRE(w.mark.GetUnwornCount(kGold) == 10);

  Sneak(w.thief, true);
  w.mark.Activate(w.thief);
  REQUIRE_THROWS_WITH(w.mark.TakeItem(w.thief, { kSword, 1 }),
                      ContainsSubstring("wears them"));
  REQUIRE(w.mark.GetInventory().GetItemCount(kSword) == 1);
  REQUIRE(w.thief.GetInventory().GetItemCount(kSword) == 0);

  Done(w);
}

// Thornswood #9823, the Light Fingers perk: "Take a worn ring or necklace".
TEST_CASE("Light Fingers takes a worn ring or necklace and nothing else worn",
          "[Thornswood9823][Thornswood6622][espm]")
{
  constexpr uint32_t kGoldRing = 0x1cf2b;      // JewelryRingGold
  constexpr uint32_t kAmuletOfTalos = 0xcc846; // ReligiousTalosMankind
  constexpr uint32_t kGoldCirclet = 0x166ff;   // a circlet
  auto w = TwoPeople();
  w.mark.SetInventory(Inventory().AddItems({ { kGoldRing, 1 },
                                             { kAmuletOfTalos, 1 },
                                             { kGoldCirclet, 1 },
                                             { kSword, 1 } }));
  Equipment eq;
  eq.inv.AddItems({ Worn(kGoldRing), Worn(kAmuletOfTalos), Worn(kGoldCirclet),
                    Worn(kSword) });
  eq.numChanges = 1;
  w.mark.SetEquipment(eq);
  Sneak(w.thief, true);
  w.mark.Activate(w.thief);

  // Without the perk a worn ring stays where it is.
  REQUIRE_THROWS_WITH(w.mark.TakeItem(w.thief, { kGoldRing, 1 }),
                      ContainsSubstring("wears them"));

  w.thief.SetGamemodeHitMods({ { "pickpocketWornJewellery", 1.f } });
  w.mark.TakeItem(w.thief, { kGoldRing, 1 });
  w.mark.TakeItem(w.thief, { kAmuletOfTalos, 1 });
  REQUIRE(w.thief.GetInventory().GetItemCount(kGoldRing) == 1);
  REQUIRE(w.thief.GetInventory().GetItemCount(kAmuletOfTalos) == 1);
  REQUIRE(w.mark.GetInventory().GetItemCount(kGoldRing) == 0);
  // Off the mark's body too, not only out of the pack.
  for (const auto& entry : w.mark.GetEquipment().inv.entries) {
    REQUIRE(entry.baseId != kGoldRing);
    REQUIRE(entry.baseId != kAmuletOfTalos);
  }

  // Nothing else that is worn, and no ring that is not there.
  REQUIRE_THROWS_WITH(w.mark.TakeItem(w.thief, { kGoldCirclet, 1 }),
                      ContainsSubstring("wears them"));
  REQUIRE_THROWS_WITH(w.mark.TakeItem(w.thief, { kSword, 1 }),
                      ContainsSubstring("wears them"));
  REQUIRE_THROWS_WITH(w.mark.TakeItem(w.thief, { kGoldRing, 1 }),
                      ContainsSubstring("wears them"));

  // It is a pickpocket's: a downed person's worn ring stays on them.
  w.mark.SetInventory(Inventory().AddItems({ { kGoldRing, 1 } }));
  Equipment ring;
  ring.inv.AddItems({ Worn(kGoldRing) });
  ring.numChanges = 2;
  w.mark.SetEquipment(ring);
  Sneak(w.thief, false);
  w.mark.SetPropertyValueDump("thornswoodDown", R"({"down":true,"at":1})",
                              false, false);
  REQUIRE_THROWS_WITH(w.mark.TakeItem(w.thief, { kGoldRing, 1 }),
                      ContainsSubstring("wears them"));

  Done(w);
}

TEST_CASE("A robbery notice follows a completed take only",
          "[Thornswood6622][espm]")
{
  ObservedRobbery observed;
  auto& w = observed.people;
  auto& receipt = *observed.receipt;
  Sneak(w.thief, true);
  w.mark.Activate(w.thief);
  REQUIRE(OpenedFor(w.p, kMark));

  w.mark.TakeItem(w.thief, { kGold, 3 });
  CHECK(receipt.arguments.empty());
  CHECK(w.mark.GetInventory().GetItemCount(kGold) == 10);

  receipt.permit = true;
  REQUIRE_THROWS(w.mark.TakeItem(w.thief, { kGold, 11 }));
  CHECK(receipt.arguments.empty());

  w.mark.TakeItem(w.thief, { kGold, 3 });
  REQUIRE(receipt.arguments.size() == 1);
  CHECK(receipt.arguments.front() ==
        nlohmann::json::array({ kMark, kThief, kGold, 3 }));
  CHECK(receipt.takenWhenNotified == 3);
  CHECK(receipt.leftWhenNotified == 7);

}

TEST_CASE("A pickpocket who stands up or walks off takes nothing more",
          "[Thornswood6622][espm]")
{
  auto w = TwoPeople();
  Sneak(w.thief, true);
  w.mark.Activate(w.thief);
  REQUIRE(OpenedFor(w.p, kMark));

  Sneak(w.thief, false);
  REQUIRE_THROWS_WITH(w.mark.TakeItem(w.thief, { kGold, 1 }),
                      ContainsSubstring("can no longer open the pack"));
  Sneak(w.thief, true);
  w.thief.SetPos({ 1000, 0, 0 });
  REQUIRE_THROWS_WITH(w.mark.TakeItem(w.thief, { kGold, 1 }),
                      ContainsSubstring("can no longer open the pack"));
  REQUIRE(w.mark.GetInventory().GetItemCount(kGold) == 10);

  Done(w);
}

TEST_CASE("Nobody pickpockets an NPC", "[Thornswood6622][espm]")
{
  auto w = TwoPeople();
  w.p.worldState.AddForm(
    std::make_unique<MpActor>(
      LocationalData{ { 50, 0, 0 }, {}, FormDesc::Tamriel() },
      w.p.CreateFormCallbacks(), kNpcBase),
    kPickpocketNpc);
  auto& npc = w.p.worldState.GetFormAt<MpActor>(kPickpocketNpc);
  REQUIRE_FALSE(npc.IsCreatedAsPlayer());

  Sneak(w.thief, true);
  REQUIRE_FALSE(MpActor::MayPickpocket(w.thief, npc));
  w.p.Messages().clear();
  npc.Activate(w.thief);
  REQUIRE_FALSE(OpenedFor(w.p, kPickpocketNpc));

  w.p.worldState.DestroyForm<MpActor>(kPickpocketNpc);
  Done(w);
}

// Thornswood #9546. Patrick, 20 Dec 2026: "Anyone can open their pack" when
// a person is down. While the gamemode's thornswoodDown record says down,
// anybody within reach opens the pack with a plain press, no sneak and no
// rob unlock, and takes what the person carries and does not wear. Once
// they are up again, the press and the take are refused.
TEST_CASE("Anybody opens a downed person's pack", "[Thornswood9546][espm]")
{
  auto w = TwoPeople();
  w.thief.SetPropertyValueDump("thornswoodCharacter", R"({"unlocks":{}})",
                               false, false);
  REQUIRE_FALSE(w.mark.IsHeldDown());
  REQUIRE_FALSE(MpActor::MaySearchDowned(w.thief, w.mark));
  w.mark.Activate(w.thief);
  REQUIRE_FALSE(OpenedFor(w.p, kMark));

  w.mark.SetPropertyValueDump("thornswoodDown", R"({"down":true,"at":1})",
                              false, false);
  REQUIRE(w.mark.IsHeldDown());
  REQUIRE(MpActor::MaySearchDowned(w.thief, w.mark));
  REQUIRE(MpActor::MayOpenPack(w.thief, w.mark));
  REQUIRE_FALSE(MpActor::MayPickpocket(w.thief, w.mark));
  REQUIRE_FALSE(MpActor::MaySearchDowned(w.mark, w.mark));

  w.thief.SetPos({ 1000, 0, 0 });
  REQUIRE_FALSE(MpActor::MaySearchDowned(w.thief, w.mark));
  w.thief.SetPos({ 0, 0, 0 });

  w.p.Messages().clear();
  w.mark.Activate(w.thief);
  REQUIRE(OpenedFor(w.p, kMark));
  // Opened plain, not in the steal window.
  bool plain = false;
  for (auto& m : w.p.Messages()) {
    if (m.userId == 0 && m.j["t"] == MsgType::OpenContainer &&
        m.j.contains("plainPack") && m.j["plainPack"] == true) {
      plain = true;
    }
  }
  REQUIRE(plain);
  w.mark.TakeItem(w.thief, { kGold, 4 });
  REQUIRE(w.thief.GetInventory().GetItemCount(kGold) == 4);
  REQUIRE(w.mark.GetInventory().GetItemCount(kGold) == 6);

  // Back on their feet: the open window takes nothing more.
  w.mark.SetPropertyValueDump("thornswoodDown", R"({"down":false,"at":2})",
                              false, false);
  REQUIRE_FALSE(w.mark.IsHeldDown());
  REQUIRE_THROWS_WITH(w.mark.TakeItem(w.thief, { kGold, 1 }),
                      ContainsSubstring("can no longer open the pack"));

  Done(w);
}
