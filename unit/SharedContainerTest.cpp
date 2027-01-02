// Thornswood #10249. A container opens for everybody who presses it, however
// many have it open, so nobody is shut out by somebody whose game crashed
// with it open. The gamemode can show one of them goods the container does not
// hold (MpObjectReference::SetGoodsShownTo): they alone are sent them, a take
// asks onTakeItem first, and a yes puts them in the taker's pack.
#include "TestUtils.hpp"
#include <catch2/catch_all.hpp>

#include "Messages.h"
#include "PartOneListener.h"
#include "SetInventoryMessage.h"
#include "TestFormIds.h"
#include "gamemode_events/GameModeEvent.h"
#include <algorithm>
#include <functional>
#include <memory>
#include <string>
#include <vector>

PartOne& GetPartOne();

namespace {
constexpr uint32_t kBarrelFirst = 0xff000c20;
constexpr uint32_t kBarrelSecond = 0xff000c21;

// Stands in for the gamemode: shows what a test says as the barrel is pressed,
// answers takes, and keeps what it was asked.
class BarrelGamemode : public PartOneListener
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
    if (name == "onActivate" && onPress) {
      onPress(nlohmann::json::parse(event.GetArgumentsJsonArray())[1]
                .get<uint32_t>());
    }
    if (name == "onTakeItem") {
      asked.push_back(nlohmann::json::parse(event.GetArgumentsJsonArray()));
      return permit;
    }
    if (name == "onGoodsMove") {
      moves.push_back(nlohmann::json::parse(event.GetArgumentsJsonArray()));
      return permit;
    }
    return true;
  }

  std::function<void(uint32_t)> onPress;
  std::vector<nlohmann::json> asked;
  std::vector<nlohmann::json> moves;
  bool permit = true;
};

struct TwoAtABarrel
{
  TwoAtABarrel()
    : p(GetPartOne())
    , gamemode(std::make_shared<BarrelGamemode>())
  {
    p.AddListener(gamemode);
    Join(0, kBarrelFirst);
    Join(1, kBarrelSecond);
    Barrel().SetInventory(Inventory());
    p.Messages().clear();
  }

  ~TwoAtABarrel()
  {
    auto& listeners = p.worldState.listeners;
    listeners.erase(std::remove(listeners.begin(), listeners.end(), gamemode),
                    listeners.end());
    for (Networking::UserId user : { 0, 1 }) {
      if (p.IsConnected(user)) {
        DoDisconnect(p, user);
      }
    }
    p.DestroyActor(kBarrelFirst);
    p.DestroyActor(kBarrelSecond);
    Barrel().SetInventory(Inventory());
  }

  void Join(Networking::UserId user, uint32_t actorId)
  {
    DoConnect(p, user);
    p.CreateActor(actorId, { 21272.f, -7816.f, -3608.f }, 0, 0x1a26f);
    p.SetUserActor(user, actorId);
    p.worldState.GetFormAt<MpActor>(actorId).RemoveAllItems();
  }

  MpObjectReference& Barrel()
  {
    return p.worldState.GetFormAt<MpObjectReference>(kBarrel);
  }
  const Inventory& PackOf(uint32_t actorId)
  {
    return p.worldState.GetFormAt<MpActor>(actorId).GetInventory();
  }

  void Press(Networking::UserId user, bool closing = false)
  {
    DoMessage(p, user,
              nlohmann::json{ { "t", MsgType::Activate },
                              { "data",
                                { { "caster", 0x14 },
                                  { "target", kBarrel },
                                  { "isSecondActivation", closing } } } });
  }
  void Take(Networking::UserId user, uint32_t baseId, uint32_t count)
  {
    DoMessage(p, user,
              nlohmann::json{ { "t", MsgType::TakeItem },
                              { "baseId", baseId },
                              { "count", count },
                              { "target", kBarrel } });
  }
  void Put(Networking::UserId user, uint32_t baseId, uint32_t count)
  {
    DoMessage(p, user,
              nlohmann::json{ { "t", MsgType::PutItem },
                              { "baseId", baseId },
                              { "count", count },
                              { "target", kBarrel } });
  }
  // What the last opening of the barrel sent this user as its contents.
  Inventory SentTo(Networking::UserId user)
  {
    Inventory sent;
    for (auto& m : p.Messages()) {
      if (m.userId == user && m.j["t"] == MsgType::UpdateProperty &&
          m.j["propName"] == "inventory") {
        sent = Inventory::FromJson(
          nlohmann::json::parse(m.j["dataDump"].get<std::string>()));
      }
    }
    return sent;
  }
  size_t OpenedFor(Networking::UserId user)
  {
    return std::count_if(
      p.Messages().begin(), p.Messages().end(), [&](auto& m) {
        return m.userId == user && m.j["t"] == MsgType::OpenContainer;
      });
  }

  PartOne& p;
  std::shared_ptr<BarrelGamemode> gamemode;
};
}

TEST_CASE("Two people have one container open, and one item goes to one of "
          "them",
          "[SharedContainer][PartOne][espm]")
{
  TwoAtABarrel w;
  w.Barrel().AddItem(kIronDagger, 1);

  w.Press(0);
  w.Press(1);
  REQUIRE(w.OpenedFor(0) == 1);
  REQUIRE(w.OpenedFor(1) == 1);
  REQUIRE(w.SentTo(1).GetItemCount(kIronDagger) == 1);

  w.Take(1, kIronDagger, 1);
  REQUIRE(w.PackOf(kBarrelSecond).GetItemCount(kIronDagger) == 1);
  REQUIRE_THROWS(w.Take(0, kIronDagger, 1));
  REQUIRE(w.PackOf(kBarrelFirst).GetItemCount(kIronDagger) == 0);

  // The lid stays up until the last of them closes it.
  w.Press(1, true);
  REQUIRE(w.Barrel().IsOpen());
  w.Press(0, true);
  REQUIRE(!w.Barrel().IsOpen());

  // Closed, it gives nothing.
  w.Barrel().AddItem(kIronDagger, 1);
  REQUIRE_THROWS_WITH(w.Take(0, kIronDagger, 1),
                      Catch::Matchers::ContainsSubstring("doesn't occupy"));
}

TEST_CASE("Somebody who leaves with a container open shuts nobody out",
          "[SharedContainer][PartOne][espm]")
{
  TwoAtABarrel w;
  w.Barrel().AddItem(kIronDagger, 1);

  // Their game crashed: they still stand there, and the server has not heard.
  w.Press(0);
  w.Press(1);
  REQUIRE(w.OpenedFor(1) == 1);
  w.Take(1, kIronDagger, 1);
  REQUIRE(w.PackOf(kBarrelSecond).GetItemCount(kIronDagger) == 1);
  w.Press(1, true);
  REQUIRE(w.Barrel().IsOpen());

  // The connection times out, and the character goes.
  w.p.SetEnabled(kBarrelFirst, false);
  REQUIRE(!w.Barrel().IsOpen());
}

TEST_CASE("Goods shown to one person are theirs alone to see and to take",
          "[SharedContainer][PartOne][espm]")
{
  TwoAtABarrel w;
  w.Barrel().AddItem(kIronDagger, 2);
  w.gamemode->onPress = [&](uint32_t actorId) {
    if (actorId == kBarrelFirst) {
      Inventory goods;
      goods.AddItem(kIronDagger, 3);
      goods.AddItem(kGold, 10);
      w.Barrel().SetGoodsShownTo(kBarrelFirst, goods);
    }
  };

  w.Press(0);
  w.Press(1);
  REQUIRE(w.SentTo(0).GetItemCount(kIronDagger) == 5);
  REQUIRE(w.SentTo(0).GetItemCount(kGold) == 10);
  REQUIRE(w.SentTo(1).GetItemCount(kIronDagger) == 2);
  REQUIRE(w.SentTo(1).GetItemCount(kGold) == 0);
  REQUIRE(w.Barrel().GetInventory().GetItemCount(kGold) == 0);
  REQUIRE_THROWS(w.Take(1, kGold, 1));
  REQUIRE(w.gamemode->asked.empty());

  // A no leaves them as they were.
  w.gamemode->permit = false;
  w.Take(0, kGold, 4);
  REQUIRE(w.gamemode->asked.size() == 1);
  REQUIRE(w.gamemode->asked[0][6] == true);
  REQUIRE(w.PackOf(kBarrelFirst).GetItemCount(kGold) == 0);
  REQUIRE(w.Barrel().GetGoodsShownTo(kBarrelFirst).GetItemCount(kGold) == 10);

  w.gamemode->permit = true;
  w.Take(0, kGold, 4);
  REQUIRE(w.PackOf(kBarrelFirst).GetItemCount(kGold) == 4);
  REQUIRE(w.Barrel().GetGoodsShownTo(kBarrelFirst).GetItemCount(kGold) == 6);

  // One stack on their screen: what is shown goes first, then what it holds,
  // each asked for by itself.
  w.gamemode->asked.clear();
  w.Take(0, kIronDagger, 4);
  REQUIRE(w.gamemode->asked.size() == 2);
  REQUIRE(w.gamemode->asked[0][3] == 3);
  REQUIRE(w.gamemode->asked[0][4] == 0);
  REQUIRE(w.gamemode->asked[0][6] == true);
  REQUIRE(w.gamemode->asked[1][3] == 1);
  REQUIRE(w.gamemode->asked[1][6] == false);
  REQUIRE(w.PackOf(kBarrelFirst).GetItemCount(kIronDagger) == 4);
  REQUIRE(w.Barrel().GetInventory().GetItemCount(kIronDagger) == 1);

  // More than both hold is refused before anybody is asked.
  w.gamemode->asked.clear();
  REQUIRE_THROWS(w.Take(0, kGold, 7));
  REQUIRE(w.gamemode->asked.empty());
  REQUIRE(w.PackOf(kBarrelFirst).GetItemCount(kGold) == 4);

  // They go when the container closes, and a press shows only its own.
  w.Press(0, true);
  REQUIRE(w.Barrel().GetGoodsShownTo(kBarrelFirst).IsEmpty());
  w.Press(0);
  REQUIRE(w.Barrel().GetGoodsShownTo(kBarrelFirst).GetItemCount(kGold) == 10);
  w.gamemode->onPress = nullptr;
  w.Press(0);
  REQUIRE(w.Barrel().GetGoodsShownTo(kBarrelFirst).IsEmpty());
}

TEST_CASE("A hold register alone handles deposits and withdrawals",
          "[SharedContainer][PartOne][espm]")
{
  TwoAtABarrel w;
  auto& actor = w.p.worldState.GetFormAt<MpActor>(kBarrelFirst);
  actor.AddItem(kGold, 10);
  w.Barrel().AddItem(kIronDagger, 1);
  Inventory rows;
  w.gamemode->onPress = [&](uint32_t actorId) {
    if (actorId == kBarrelFirst) {
      w.Barrel().SetGoodsShownTo(actorId, rows, true);
    }
  };
  w.Press(0);
  w.Press(1);
  REQUIRE(w.SentTo(0).IsEmpty());
  REQUIRE(w.SentTo(1).GetItemCount(kIronDagger) == 1);
  REQUIRE(w.Barrel().UsesGoodsRegister(kBarrelFirst));
  REQUIRE_FALSE(w.Barrel().UsesGoodsRegister(kBarrelSecond));

  // An empty view still handles deposits. Permission to handle the request
  // does not mean the native chest should store the same money.
  w.Put(0, kGold, 4);
  auto& moves = w.gamemode->moves;
  REQUIRE(moves.size() == 1);
  REQUIRE(moves[0][0] == kBarrel);
  REQUIRE(moves[0][1] == kBarrelFirst);
  REQUIRE(moves[0][2] == false);
  REQUIRE(moves[0][3]["baseId"] == kGold);
  REQUIRE(moves[0][3]["count"] == 4);
  REQUIRE(w.PackOf(kBarrelFirst).GetItemCount(kGold) == 10);
  REQUIRE(w.Barrel().GetInventory().GetItemCount(kGold) == 0);
  REQUIRE_THROWS(w.Put(0, kGold, 11));
  w.Take(0, kIronDagger, 1);
  REQUIRE(moves.size() == 1);
  w.Take(1, kIronDagger, 1);
  REQUIRE(w.PackOf(kBarrelSecond).GetItemCount(kIronDagger) == 1);

  w.Press(0, true);
  REQUIRE_FALSE(w.Barrel().UsesGoodsRegister(kBarrelFirst));
  rows.AddItem(kGold, 6);
  w.Press(0);
  REQUIRE(w.SentTo(0).GetItemCount(kGold) == 6);
  w.Take(0, kGold, 7);
  REQUIRE(moves.size() == 1);
  w.Take(0, kGold, 4);
  REQUIRE(moves.size() == 2);
  REQUIRE(moves[1][2] == true);
  REQUIRE(moves[1][3]["count"] == 4);
  REQUIRE(w.PackOf(kBarrelFirst).GetItemCount(kGold) == 10);
  REQUIRE(w.Barrel().GetInventory().GetItemCount(kGold) == 0);

  w.gamemode->permit = false;
  w.gamemode->onPress = nullptr;
  w.Press(0);
  w.Put(0, kGold, 1);
  REQUIRE(moves.size() == 3);
  REQUIRE(w.PackOf(kBarrelFirst).GetItemCount(kGold) == 10);
  REQUIRE(w.Barrel().GetInventory().GetItemCount(kGold) == 0);
  w.p.SetEnabled(kBarrelFirst, false);
  REQUIRE_FALSE(w.Barrel().UsesGoodsRegister(kBarrelFirst));
  REQUIRE(w.Barrel().GetGoodsShownTo(kBarrelFirst).IsEmpty());
}
