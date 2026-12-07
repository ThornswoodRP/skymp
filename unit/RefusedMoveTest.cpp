// Thornswood #8300 and #4916. The client moves an item on its own screen
// first and asks the server after. When the gamemode refuses a put, a take or
// a drop, the server's inventories stay as they were, and the server sends
// the actor their inventory as it holds it, so the item is back where it was
// on their screen too. Before this, a refused move sent nothing, and a pair
// of cuffs locked on a prisoner's wrists, or a quest item, looked gone from
// the pack until something else sent it.
#include "TestUtils.hpp"
#include <catch2/catch_all.hpp>

#include "Messages.h"
#include "PartOneListener.h"
#include "SetInventoryMessage.h"
#include "TestFormIds.h"
#include "gamemode_events/GameModeEvent.h"
#include <memory>
#include <string>
#include <vector>

PartOne& GetPartOne();

namespace {
constexpr uint32_t kMover = 0xff000000;
// BarrelFood01, as in PartOne_ActivateTest's put and take.
constexpr uint32_t kBarrel = 0x20570;

// Refuses the one event named while armed (PartOne is shared and keeps every
// listener), and counts what it refused.
class Refuse : public PartOneListener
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
    if (event.GetName() != name) {
      return true;
    }
    refused++;
    return false;
  }

  std::string name;
  int refused = 0;
};

std::vector<Inventory> SentInventories(PartOne& p)
{
  std::vector<Inventory> sent;
  for (auto& m : p.Messages()) {
    if (m.userId != 0) {
      continue;
    }
    if (auto inv = dynamic_cast<SetInventoryMessage*>(m.message.get())) {
      sent.push_back(inv->inventory);
    }
  }
  return sent;
}

MpActor& Mover(PartOne& p, const NiPoint3& pos, uint32_t cellOrWorld)
{
  DoConnect(p, 0);
  p.CreateActor(kMover, pos, 0, cellOrWorld);
  p.SetUserActor(0, kMover);
  auto& actor = p.worldState.GetFormAt<MpActor>(kMover);
  actor.RemoveAllItems();
  return actor;
}

void Done(PartOne& p, std::shared_ptr<Refuse>& refuse)
{
  refuse->name.clear();
  DoDisconnect(p, 0);
  p.DestroyActor(kMover);
}
}

TEST_CASE("A refused drop sends the dropper their pack as the server has it",
          "[RefusedMove]")
{
  PartOne& p = GetPartOne();
  auto refuse = std::make_shared<Refuse>();
  p.AddListener(refuse);
  auto& actor = Mover(p, { 1, 2, 3 }, 0x3c);
  actor.AddItem(kIronDagger, 1);
  p.Tick();
  p.Messages().clear();

  refuse->name = "onDropItem";
  DoMessage(p, 0,
            nlohmann::json{ { "t", MsgType::DropItem },
                            { "baseId", kIronDagger },
                            { "count", 1 } });
  p.Tick(); // the inventory goes at the end of the tick
  REQUIRE(refuse->refused == 1);
  REQUIRE(actor.GetInventory().GetItemCount(kIronDagger) == 1);

  auto sent = SentInventories(p);
  REQUIRE(sent.size() == 1);
  REQUIRE(sent[0] == actor.GetInventory());
  REQUIRE(sent[0].GetItemCount(kIronDagger) == 1);

  // Not refused: the drop goes through, and the dagger is on the ground.
  refuse->name.clear();
  p.Messages().clear();
  DoMessage(p, 0,
            nlohmann::json{ { "t", MsgType::DropItem },
                            { "baseId", kIronDagger },
                            { "count", 1 } });
  p.Tick();
  REQUIRE(refuse->refused == 1);
  REQUIRE(actor.GetInventory().GetItemCount(kIronDagger) == 0);

  Done(p, refuse);
}

TEST_CASE("A refused put or take sends the mover their pack as the server "
          "has it",
          "[RefusedMove][espm]")
{
  PartOne& p = GetPartOne();
  auto refuse = std::make_shared<Refuse>();
  p.AddListener(refuse);
  auto& barrel = p.worldState.GetFormAt<MpObjectReference>(kBarrel);
  auto& actor = Mover(p, { 21272.0000, -7816.0000, -3608.0000 }, 0x1a26f);
  barrel.Activate(actor); // the mover occupies the barrel
  actor.AddItem(kIronDagger, 2);
  p.Tick();
  p.Messages().clear();
  const uint32_t inBarrel = barrel.GetInventory().GetItemCount(kIronDagger);

  // A refused put: nothing moves, and the pack goes back with both daggers.
  refuse->name = "onPutItem";
  DoMessage(p, 0,
            { { "t", MsgType::PutItem },
              { "baseId", kIronDagger },
              { "count", 2 },
              { "target", kBarrel } });
  p.Tick();
  REQUIRE(refuse->refused == 1);
  REQUIRE(actor.GetInventory().GetItemCount(kIronDagger) == 2);
  REQUIRE(barrel.GetInventory().GetItemCount(kIronDagger) == inBarrel);
  {
    auto sent = SentInventories(p);
    REQUIRE(sent.size() == 1);
    REQUIRE(sent[0] == actor.GetInventory());
    REQUIRE(sent[0].GetItemCount(kIronDagger) == 2);
  }

  // Put through, then a refused take: nothing moves, and the pack goes back
  // without the dagger the client already showed in it.
  refuse->name.clear();
  DoMessage(p, 0,
            { { "t", MsgType::PutItem },
              { "baseId", kIronDagger },
              { "count", 2 },
              { "target", kBarrel } });
  p.Tick();
  REQUIRE(actor.GetInventory().GetItemCount(kIronDagger) == 0);
  REQUIRE(barrel.GetInventory().GetItemCount(kIronDagger) == inBarrel + 2);

  p.Messages().clear();
  refuse->name = "onTakeItem";
  DoMessage(p, 0,
            { { "t", MsgType::TakeItem },
              { "baseId", kIronDagger },
              { "count", 1 },
              { "target", kBarrel } });
  p.Tick();
  REQUIRE(refuse->refused == 2);
  REQUIRE(actor.GetInventory().GetItemCount(kIronDagger) == 0);
  REQUIRE(barrel.GetInventory().GetItemCount(kIronDagger) == inBarrel + 2);
  {
    auto sent = SentInventories(p);
    REQUIRE(sent.size() == 1);
    REQUIRE(sent[0] == actor.GetInventory());
    REQUIRE(sent[0].GetItemCount(kIronDagger) == 0);
  }

  // Not refused: the take goes through.
  refuse->name.clear();
  DoMessage(p, 0,
            { { "t", MsgType::TakeItem },
              { "baseId", kIronDagger },
              { "count", 2 },
              { "target", kBarrel } });
  p.Tick();
  REQUIRE(actor.GetInventory().GetItemCount(kIronDagger) == 2);

  Done(p, refuse);
}
