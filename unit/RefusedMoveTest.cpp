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
#include <algorithm>
#include <limits>
#include <memory>
#include <string>
#include <vector>

PartOne& GetPartOne();

namespace {
constexpr uint32_t kMover = 0xff000000;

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
    if (taker && source && std::string(event.GetName()) == "onLootTaken") {
      looted.push_back(nlohmann::json::parse(event.GetArgumentsJsonArray()));
      takenAtNotice = taker->GetInventory().GetItemCount(kIronDagger);
      leftAtNotice = source->GetInventory().GetItemCount(kIronDagger);
    }
    if (event.GetName() != name) {
      return true;
    }
    refused++;
    return false;
  }

  std::string name;
  int refused = 0;
  MpActor* taker = nullptr;
  MpObjectReference* source = nullptr;
  uint32_t takenAtNotice = 0, leftAtNotice = 0;
  std::vector<nlohmann::json> looted;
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
  refuse->taker = nullptr;
  refuse->source = nullptr;
  auto& listeners = p.worldState.listeners;
  listeners.erase(std::remove(listeners.begin(), listeners.end(), refuse),
                    listeners.end());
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
  refuse->source = &barrel;
  refuse->taker = &actor;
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
  REQUIRE(refuse->looted.empty());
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
  REQUIRE(refuse->looted.size() == 1);
  CHECK(refuse->looted.front() ==
        nlohmann::json::array({ kMover, kBarrel, kIronDagger, 2 }));
  CHECK(refuse->takenAtNotice == 2);
  CHECK(refuse->leftAtNotice == inBarrel);

  Done(p, refuse);
}

// Thornswood #8348. The engine refuses some moves itself, before the gamemode
// is asked or after it said yes. Each of those is answered the same way: the
// mover gets their pack as the server has it. Before, each sent nothing, and
// the item looked moved on the mover's screen.
namespace {
constexpr uint32_t kRefusingThief = 0xff000b20;
constexpr uint32_t kRefusingMark = 0xff000b21;

// Counts every gamemode event by name, refusing none.
class EventsHeard : public PartOneListener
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
    if (listening) {
      names.push_back(event.GetName());
    }
    return true;
  }

  bool listening = false;
  std::vector<std::string> names;
};

nlohmann::json DropMessage(uint32_t baseId, uint32_t count)
{
  return { { "t", MsgType::DropItem },
           { "baseId", baseId },
           { "count", count } };
}

nlohmann::json MoveMessage(MsgType t, uint32_t target, uint32_t baseId,
                           uint32_t count)
{
  return {
    { "t", t }, { "baseId", baseId }, { "count", count }, { "target", target }
  };
}

bool NotAsked(const EventsHeard& heard, const char* name = "onDropItem")
{
  return std::find(heard.names.begin(), heard.names.end(), name) ==
    heard.names.end();
}

// The one pack sent to the mover since the messages were last cleared.
Inventory OnePackSentBack(PartOne& p)
{
  p.Tick(); // the inventory goes at the end of the tick
  auto sent = SentInventories(p);
  REQUIRE(sent.size() == 1);
  return sent[0];
}
}

TEST_CASE("Unidentified and stale drops send back the unchanged pack",
          "[RefusedMove][NamedDrop]")
{
  auto& p = GetPartOne();
  auto heard = std::make_shared<EventsHeard>();
  p.AddListener(heard);
  auto& actor = Mover(p, { 1, 2, 3 }, 0x3c);
  constexpr uint32_t base = 0x000AADB7;
  Inventory::ExtraData first, other;
  first.name = "Notes (book 123456789001)";
  other.name = "Notes (book 123456789002)";
  actor.AddItems({ Inventory::Entry(base, 1, first) });
  auto refused = [&](const nlohmann::json& request) {
    p.Tick();
    p.Messages().clear();
    const auto before = actor.GetInventory();
    const auto drops = p.worldState.numDrops;
    heard->listening = true;
    DoMessage(p, 0, request);
    REQUIRE(OnePackSentBack(p) == before);
    REQUIRE(actor.GetInventory() == before);
    REQUIRE(p.worldState.numDrops == drops);
    REQUIRE(NotAsked(*heard));
  };

  // Even if just one stack remains, don't fall back to it.
  auto request = DropMessage(base, 1);
  request["t"] = MsgType::DropNamedItem;
  refused(request);
  request["name"] = "";
  refused(request);
  request["name"] = *other.name;
  refused(request);

  actor.AddItems({ Inventory::Entry(base, 1, other) });
  refused(DropMessage(base, 1)); // legacy request with two possible names
  request["count"] = 0;
  refused(request);
  request["count"] = 2;
  refused(request);
  request["count"] = 1;
  other.owner = 0xff000101;
  actor.AddItems({ Inventory::Entry(base, 1, other) });
  refused(request); // same name on two different owners
}

TEST_CASE("The engine's own refusals of a drop send the dropper their pack",
          "[RefusedMove][Thornswood8348]")
{
  PartOne& p = GetPartOne();
  auto heard = std::make_shared<EventsHeard>();
  p.AddListener(heard);
  auto refuse = std::make_shared<Refuse>();
  auto& actor = Mover(p, { 1, 2, 3 }, 0x3c);
  actor.AddItem(kGold, 10);
  actor.AddItem(kIronDagger, 1);
  p.Tick();
  heard->listening = true;

  SECTION("gold")
  {
    p.Messages().clear();
    DoMessage(p, 0, DropMessage(kGold, 3));
    auto sent = OnePackSentBack(p);
    REQUIRE(sent == actor.GetInventory());
    REQUIRE(sent.GetItemCount(kGold) == 10);
    REQUIRE(NotAsked(*heard)); // refused before the gamemode was asked
  }

  SECTION("past the number of drops a server makes before a restart")
  {
    const int was = p.worldState.numDrops;
    p.worldState.numDrops = WorldState::kMaxDrops + 1;
    p.Messages().clear();
    DoMessage(p, 0, DropMessage(kIronDagger, 1));
    p.worldState.numDrops = was;
    auto sent = OnePackSentBack(p);
    REQUIRE(sent.GetItemCount(kIronDagger) == 1);
    REQUIRE(actor.GetInventory().GetItemCount(kIronDagger) == 1);
    REQUIRE(NotAsked(*heard));
  }

  SECTION("more than the dropper holds")
  {
    p.Messages().clear();
    REQUIRE_THROWS_WITH(
      DoMessage(p, 0, DropMessage(kIronDagger, 5)),
      Catch::Matchers::ContainsSubstring("doesn't have enough"));
    auto sent = OnePackSentBack(p);
    REQUIRE(sent.GetItemCount(kIronDagger) == 1);
    REQUIRE(actor.GetInventory().GetItemCount(kIronDagger) == 1);
    // Thornswood #8405: refused before the gamemode was asked.
    REQUIRE(NotAsked(*heard));
  }

  heard->listening = false;
  Done(p, refuse);
}

TEST_CASE("The engine's own refusals of a put or take send the mover their "
          "pack",
          "[RefusedMove][Thornswood8348][espm]")
{
  PartOne& p = GetPartOne();
  auto heard = std::make_shared<EventsHeard>();
  p.AddListener(heard);
  auto refuse = std::make_shared<Refuse>();
  auto& barrel = p.worldState.GetFormAt<MpObjectReference>(kBarrel);
  auto& actor = Mover(p, { 21272.0000, -7816.0000, -3608.0000 }, 0x1a26f);
  actor.AddItem(kIronDagger, 2);
  p.Tick();
  const uint32_t inBarrel = barrel.GetInventory().GetItemCount(kIronDagger);
  heard->listening = true;

  // The mover has not opened the barrel: a put and a take are refused.
  p.Messages().clear();
  REQUIRE_THROWS_WITH(
    DoMessage(p, 0, MoveMessage(MsgType::PutItem, kBarrel, kIronDagger, 2)),
    Catch::Matchers::ContainsSubstring("doesn't occupy"));
  REQUIRE(OnePackSentBack(p).GetItemCount(kIronDagger) == 2);

  p.Messages().clear();
  REQUIRE_THROWS_WITH(
    DoMessage(p, 0, MoveMessage(MsgType::TakeItem, kBarrel, kIronDagger, 1)),
    Catch::Matchers::ContainsSubstring("doesn't occupy"));
  REQUIRE(OnePackSentBack(p).GetItemCount(kIronDagger) == 2);

  // A put into something that is not there.
  p.Messages().clear();
  REQUIRE_THROWS(DoMessage(
    p, 0, MoveMessage(MsgType::PutItem, 0xff0fff0f, kIronDagger, 2)));
  REQUIRE(OnePackSentBack(p).GetItemCount(kIronDagger) == 2);

  // Opened: a put of more than the mover holds, and a take of more than the
  // barrel holds, are refused, and the gamemode is not asked about either
  // (Thornswood #8405: they used to be refused after it said yes).
  barrel.Activate(actor);
  p.Messages().clear();
  REQUIRE_THROWS_WITH(
    DoMessage(p, 0, MoveMessage(MsgType::PutItem, kBarrel, kIronDagger, 5)),
    Catch::Matchers::ContainsSubstring("doesn't have enough"));
  REQUIRE(OnePackSentBack(p).GetItemCount(kIronDagger) == 2);

  p.Messages().clear();
  REQUIRE_THROWS(DoMessage(
    p, 0,
    MoveMessage(MsgType::TakeItem, kBarrel, kIronDagger, inBarrel + 100)));
  REQUIRE(OnePackSentBack(p).GetItemCount(kIronDagger) == 2);
  REQUIRE(barrel.GetInventory().GetItemCount(kIronDagger) == inBarrel);
  REQUIRE(NotAsked(*heard, "onPutItem"));
  REQUIRE(NotAsked(*heard, "onTakeItem"));

  // A put into a barrel whose stack of daggers is full: refused before the
  // gamemode is asked too.
  const Inventory barrelWas = barrel.GetInventory();
  barrel.SetInventory(Inventory().AddItems(
    { { kIronDagger, std::numeric_limits<uint32_t>::max() } }));
  p.Messages().clear();
  REQUIRE_THROWS_WITH(
    DoMessage(p, 0, MoveMessage(MsgType::PutItem, kBarrel, kIronDagger, 1)),
    Catch::Matchers::ContainsSubstring("a stack would pass its limit"));
  REQUIRE(OnePackSentBack(p).GetItemCount(kIronDagger) == 2);
  REQUIRE(NotAsked(*heard, "onPutItem"));
  barrel.SetInventory(barrelWas);

  // Asked only about a move that then happens.
  DoMessage(p, 0, MoveMessage(MsgType::PutItem, kBarrel, kIronDagger, 1));
  REQUIRE_FALSE(NotAsked(*heard, "onPutItem"));
  REQUIRE(actor.GetInventory().GetItemCount(kIronDagger) == 1);

  heard->listening = false;
  Done(p, refuse);
}

TEST_CASE("A drop that can't be put on the ground stays in the pack",
          "[RefusedMove][Thornswood8406][espm]")
{
  // Thornswood #8406. The entry used to leave the pack before PlaceAtMe, so
  // a drop it placed nothing for was lost from both, and drops were then
  // turned off for everybody. Now such a drop is refused before the gamemode
  // is asked, and the pack keeps it.
  PartOne& p = GetPartOne();
  auto heard = std::make_shared<EventsHeard>();
  p.AddListener(heard);
  auto refuse = std::make_shared<Refuse>();
  auto& actor = Mover(p, { 1, 2, 3 }, 0x3c);
  const int dropsWere = p.worldState.numDrops;

  SECTION("an explosion, which PlaceAtMe does not place")
  {
    // The first explosion in Skyrim.esm. The browser lists records by type
    // only for a few types, EXPL not among them, so the ids are read in turn.
    uint32_t explosion = 0;
    auto& br = p.GetEspm().GetBrowser();
    for (uint32_t id = 1; id < 0x110000 && !explosion; ++id) {
      auto rec = br.LookupById(id).rec;
      if (rec && rec->GetType() == "EXPL") {
        explosion = id;
      }
    }
    REQUIRE(explosion != 0);
    actor.AddItem(explosion, 1);
    p.Tick();
    heard->listening = true;
    p.Messages().clear();
    DoMessage(p, 0, DropMessage(explosion, 1));
    REQUIRE(OnePackSentBack(p).GetItemCount(explosion) == 1);
    REQUIRE(actor.GetInventory().GetItemCount(explosion) == 1);
    REQUIRE(NotAsked(*heard));
  }

  SECTION("a base with no record in the load order")
  {
    constexpr uint32_t kNoRecord = 0x00fffff0;
    REQUIRE(!p.GetEspm().GetBrowser().LookupById(kNoRecord).rec);
    actor.AddItem(kNoRecord, 1);
    p.Tick();
    heard->listening = true;
    p.Messages().clear();
    DoMessage(p, 0, DropMessage(kNoRecord, 1));
    REQUIRE(OnePackSentBack(p).GetItemCount(kNoRecord) == 1);
    REQUIRE(NotAsked(*heard));
  }

  // Nothing was placed, and drops still work for everybody.
  REQUIRE(p.worldState.numDrops == dropsWere);
  actor.AddItem(kIronDagger, 1);
  DoMessage(p, 0, DropMessage(kIronDagger, 1));
  REQUIRE(actor.GetInventory().GetItemCount(kIronDagger) == 0);
  REQUIRE(p.worldState.numDrops == dropsWere + 1);

  heard->listening = false;
  Done(p, refuse);
}

TEST_CASE("A pickpocket's refused take sends the thief their pack",
          "[RefusedMove][Thornswood8348][espm]")
{
  PartOne& p = GetPartOne();
  DoConnect(p, 0);
  p.CreateActor(kRefusingThief, { 0, 0, 0 }, 0, 0x3c, 1);
  p.SetUserActor(0, kRefusingThief);
  p.CreateActor(kRefusingMark, { 100, 0, 0 }, 0, 0x3c, 2);
  auto& thief = p.worldState.GetFormAt<MpActor>(kRefusingThief);
  auto& mark = p.worldState.GetFormAt<MpActor>(kRefusingMark);
  thief.RemoveAllItems();
  thief.AddItem(kIronDagger, 1);
  mark.SetInventory(Inventory().AddItems({ { kGold, 10 }, Worn(kSword) }));
  Equipment eq;
  eq.inv.AddItems({ Worn(kSword) });
  eq.numChanges = 1;
  mark.SetEquipment(eq);
  thief.SetAnimationVariableBool(AnimationVariableBool::kVariable_IsSneaking,
                                 true);
  mark.Activate(thief); // the steal window opens
  p.Tick();

  // A worn piece.
  p.Messages().clear();
  REQUIRE_THROWS_WITH(
    DoMessage(p, 0, MoveMessage(MsgType::TakeItem, kRefusingMark, kSword, 1)),
    Catch::Matchers::ContainsSubstring("wears them"));
  {
    auto sent = OnePackSentBack(p);
    REQUIRE(sent == thief.GetInventory());
    REQUIRE(sent.GetItemCount(kSword) == 0);
    REQUIRE(sent.GetItemCount(kIronDagger) == 1);
  }

  // The thief stood up: no more takes.
  thief.SetAnimationVariableBool(AnimationVariableBool::kVariable_IsSneaking,
                                 false);
  p.Messages().clear();
  REQUIRE_THROWS_WITH(
    DoMessage(p, 0, MoveMessage(MsgType::TakeItem, kRefusingMark, kGold, 1)),
    Catch::Matchers::ContainsSubstring("can no longer open the pack"));
  REQUIRE(OnePackSentBack(p).GetItemCount(kGold) == 0);
  REQUIRE(mark.GetInventory().GetItemCount(kGold) == 10);

  DoDisconnect(p, 0);
  p.DestroyActor(kRefusingThief);
  p.DestroyActor(kRefusingMark);
}
