#include "TestUtils.hpp"
#include <algorithm>
#include <catch2/catch_all.hpp>
#include <string>
#include <vector>

#include "MpObjectReference.h"
#include "PartOne.h"

PartOne& GetPartOne();

// Thornswood #6272: a pickup reached the gamemode only as onActivate, with no
// item and no count, so gold picked up off the ground was never in the gold
// and trade log. onPickUpItem says what the pickup gave, to whom, and who
// dropped it there, once it is in the pack.

namespace {
class PickUpListener : public FakeListener
{
public:
  bool OnMpApiEvent(const GameModeEvent& event) override
  {
    if (std::string(event.GetName()) == "onPickUpItem") {
      pickUps.push_back(event.GetArgumentsJsonArray());
    }
    return answer;
  }

  std::vector<std::string> pickUps;
  bool answer = true;
};

// owner: who the item was taken from (Thornswood #9080), 0 for nobody.
std::string Args(uint32_t refrId, uint32_t actorId, uint32_t baseId,
                 uint32_t count, uint32_t droppedBy, uint32_t owner = 0)
{
  return "[" + std::to_string(refrId) + "," + std::to_string(actorId) + "," +
    std::to_string(baseId) + "," + std::to_string(count) + "," +
    std::to_string(droppedBy) + "," + std::to_string(owner) + "]";
}

struct Setup
{
  explicit Setup(NiPoint3 pos = { 1, 2, 3 }, uint32_t baseId = 0x3c)
    : p(GetPartOne())
  {
    listener = std::make_shared<PickUpListener>();
    p.AddListener(listener);
    DoConnect(p, 0);
    p.CreateActor(0xff000000, pos, 0, baseId);
    p.SetUserActor(0, 0xff000000);
    ac = &p.worldState.GetFormAt<MpActor>(0xff000000);
    ac->RemoveAllItems();
  }

  ~Setup()
  {
    p.DestroyActor(0xff000000);
    DoDisconnect(p, 0);
    auto& ls = p.worldState.listeners;
    ls.erase(std::remove(ls.begin(), ls.end(), listener), ls.end());
  }

  PartOne& p;
  std::shared_ptr<PickUpListener> listener;
  MpActor* ac = nullptr;
};

constexpr uint32_t kGold001 = 0x0000000f;
}

TEST_CASE("Gold picked up off the ground tells the gamemode what and to whom",
          "[PickUpItemEvent][espm]")
{
  Setup s;
  // Each section runs this again on the one shared server, and a picked-up
  // 0xff reference is deleted, so each gets an id of its own.
  static uint32_t nextGoldId = 0xff000300;
  const uint32_t goldId = nextGoldId++;
  s.p.worldState.AddForm(
    std::make_unique<MpObjectReference>(
      LocationalData{ { 1, 2, 3 }, {}, FormDesc::Tamriel() },
      s.p.CreateFormCallbacks(), kGold001, "MISC"),
    goldId);
  auto& gold = s.p.worldState.GetFormAt<MpObjectReference>(goldId);
  gold.SetCount(1500);

  SECTION("Nobody dropped it")
  {
    gold.Activate(*s.ac);
    REQUIRE(s.ac->GetInventory().GetItemCount(kGold001) == 1500);
    REQUIRE(
      s.listener->pickUps ==
      std::vector<std::string>{ Args(goldId, 0xff000000, kGold001, 1500, 0) });
  }

  SECTION("A character dropped it")
  {
    gold.SetDroppedBy(0xff000200);
    gold.Activate(*s.ac);
    REQUIRE(s.ac->GetInventory().GetItemCount(kGold001) == 1500);
    REQUIRE(s.listener->pickUps ==
            std::vector<std::string>{
              Args(goldId, 0xff000000, kGold001, 1500, 0xff000200,
                   0xff000200) });
  }

  SECTION("A false answer cannot take back what is already given")
  {
    s.listener->answer = false;
    // onActivate is refused by the same answer, so nothing moves and nothing
    // is said: a pickup is refused there, before it gives.
    gold.Activate(*s.ac);
    REQUIRE(s.ac->GetInventory().GetItemCount(kGold001) == 0);
    REQUIRE(s.listener->pickUps.empty());
  }

  SECTION("A picked-up reference gives once, and says so once")
  {
    gold.Activate(*s.ac);
    gold.Activate(*s.ac);
    REQUIRE(s.ac->GetInventory().GetItemCount(kGold001) == 1500);
    REQUIRE(s.listener->pickUps.size() == 1);
  }
}

TEST_CASE("A dropped piece picked up names its dropper",
          "[PickUpItemEvent][espm]")
{
  Setup s;
  constexpr uint32_t ironDagger = 0x0001397E;
  s.ac->AddItem(ironDagger, 1);
  DoMessage(s.p, 0,
            nlohmann::json{ { "t", MsgType::DropItem },
                            { "baseId", ironDagger },
                            { "count", 1 } });
  s.p.Tick();
  REQUIRE(s.ac->GetInventory().GetItemCount(ironDagger) == 0);

  MpObjectReference* refr = nullptr;
  for (uint32_t id = 0xff000001; id < 0xff000100; ++id) {
    auto r = std::dynamic_pointer_cast<MpObjectReference>(
      s.p.worldState.LookupFormByIdNoLoad(id));
    if (r && r->GetBaseId() == ironDagger && !r->IsDeleted() &&
        !r->IsHarvested()) {
      refr = r.get();
    }
  }
  REQUIRE(refr != nullptr);
  const uint32_t refrId = refr->GetFormId();

  refr->Activate(*s.ac);
  REQUIRE(s.ac->GetInventory().GetItemCount(ironDagger) == 1);
  REQUIRE(s.listener->pickUps ==
          std::vector<std::string>{
            Args(refrId, 0xff000000, ironDagger, 1, 0xff000000) });
}

TEST_CASE("A harvest says what the flora gave", "[PickUpItemEvent][espm]")
{
  Setup s({ 22572, -8634, -3597 }, 0x1a26f);

  // PurpleMountainFlower in Whiterun, as "Activate PurpleMountainFlower in
  // Whiterun" (PartOne_ActivateTest) picks it.
  const uint32_t refrId = 0x0100122a;
  const uint32_t MountainFlower01Purple = 0x77e1e;
  auto& ref = s.p.worldState.GetFormAt<MpObjectReference>(refrId);
  ref.SetHarvested(false);

  ref.Activate(*s.ac);
  REQUIRE(ref.IsHarvested());
  REQUIRE(s.listener->pickUps ==
          std::vector<std::string>{
            Args(refrId, 0xff000000, MountainFlower01Purple, 1, 0) });
}
