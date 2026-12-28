#include "MpChangeForms.h"
#include "TestUtils.hpp"
#include <algorithm>
#include <catch2/catch_all.hpp>
#include <map>
#include <slikenet/BitStream.h>

#include "MessageSerializerFactory.h"
#include "MpObjectReference.h"
#include "PartOne.h"

PartOne& GetPartOne();
extern espm::Loader& GetEspmLoader();

namespace {
MpObjectReference* FindDrop(PartOne& partOne, uint32_t baseId)
{
  MpObjectReference* refr = nullptr;
  for (uint32_t id = 0xff000001; id < 0xff000100; ++id) {
    auto r = std::dynamic_pointer_cast<MpObjectReference>(
      partOne.worldState.LookupFormByIdNoLoad(id));
    if (r && r->GetBaseId() == baseId && !r->IsDeleted() &&
        !r->IsHarvested()) {
      refr = r.get();
    }
  }
  return refr;
}

// The change form as a save writes it and a load reads it back.
MpChangeForm ThroughJson(const MpChangeForm& changeForm)
{
  static simdjson::dom::parser parser;
  std::string dump = MpChangeForm::ToJson(changeForm).dump();
  simdjson::dom::element element = parser.parse(dump).value();
  return MpChangeForm::JsonToChangeForm(element);
}
}

TEST_CASE("Dropping an item", "[DropItemTest]")
{
  auto& partOne = GetPartOne();
  // an iron dagger
  constexpr uint32_t ironDagger = 0x0001397E;
  constexpr uint32_t ironSword = 0x00012EB7;
  DoConnect(partOne, 0);

  partOne.CreateActor(0xff000000, { 1, 2, 3 }, 0, 0x3c);
  partOne.SetUserActor(0, 0xff000000);

  MpActor& ac = partOne.worldState.GetFormAt<MpActor>(0xff000000);

  ac.RemoveAllItems();
  REQUIRE(ac.GetInventory().GetTotalItemCount() == 0);
  ac.AddItem(ironDagger, 1);
  REQUIRE(ac.GetInventory().GetTotalItemCount() == 1);
  partOne.Messages().clear();
  REQUIRE(partOne.Messages().size() == 0);
  DoMessage(partOne, 0,
            nlohmann::json{ { "t", MsgType::DropItem },
                            { "baseId", ironDagger },
                            { "count", 1 } });
  // 1 message from here and another 1 is comming from actionListener
  partOne.Tick();
  REQUIRE(partOne.Messages().size() == 2);
  REQUIRE(ac.GetInventory().GetItemCount(ironDagger) == 0);
  MpObjectReference& refr =
    partOne.worldState.GetFormAt<MpObjectReference>(0xff000001);
  REQUIRE(refr.GetBaseId() == ironDagger);
  REQUIRE(refr.GetPos().x == 1.f);
  REQUIRE(refr.GetPos().y == 2.f);
  REQUIRE(refr.GetPos().z == 3.f);
  ac.AddItem(ironSword, 5);
  partOne.Messages().clear();
  REQUIRE(partOne.Messages().size() == 0);
  DoMessage(partOne, 0,
            nlohmann::json{ { "t", MsgType::DropItem },
                            { "baseId", ironSword },
                            { "count", 5 } });
  partOne.Tick();
  REQUIRE(partOne.Messages().size() == 2);
  REQUIRE(ac.GetInventory().GetItemCount(ironSword) == 0);
}

TEST_CASE("A dropped piece keeps its extra through the pickup",
          "[DropItemTest]")
{
  auto& partOne = GetPartOne();
  constexpr uint32_t ironDagger = 0x0001397E;
  constexpr uint32_t ironSword = 0x00012EB7;
  constexpr uint32_t ironHelmet = 0x00012E4D;
  // MISC dunRagnTorstensKey in Skyrim.esm, a named piece of a plain MISC.
  // A KEYM key has its own case below (Thornswood #7171).
  constexpr uint32_t houseKey = 0x000AADB7;
  DoConnect(partOne, 0);

  partOne.CreateActor(0xff000000, { 1, 2, 3 }, 0, 0x3c);
  partOne.SetUserActor(0, 0xff000000);
  MpActor& ac = partOne.worldState.GetFormAt<MpActor>(0xff000000);

  Inventory::ExtraData named;
  named.name = "Key to the Thornwood house";

  Inventory::ExtraData enchanted;
  enchanted.enchantmentId = 0xff000abc;
  enchanted.maxCharge = 800.f;
  enchanted.chargePercent = 40.f;
  enchanted.name = "Iron Sword of Frost";

  Inventory::ExtraData worn;
  worn.health = 0.85f;
  worn.name = "Iron Helmet (85%)";

  std::vector<Inventory::Entry> pieces = {
    Inventory::Entry(houseKey, 1, named),
    Inventory::Entry(ironSword, 1, enchanted),
    Inventory::Entry(ironHelmet, 1, worn)
  };

  for (auto& piece : pieces) {
    ac.RemoveAllItems();
    // a plain item of another base, so the pack is not just the piece
    ac.AddItem(ironDagger, 1);
    ac.AddItems({ piece });

    DoMessage(partOne, 0,
              nlohmann::json{ { "t", MsgType::DropItem },
                              { "baseId", piece.baseId },
                              { "count", 1 } });
    partOne.Tick();
    REQUIRE(ac.GetInventory().GetItemCount(piece.baseId) == 0);
    REQUIRE(ac.GetInventory().GetItemCount(ironDagger) == 1);

    MpObjectReference* refr = nullptr;
    for (uint32_t id = 0xff000001; id < 0xff000100; ++id) {
      auto r = std::dynamic_pointer_cast<MpObjectReference>(
        partOne.worldState.LookupFormById(id));
      if (r && r->GetBaseId() == piece.baseId && !r->IsDeleted() &&
          !r->IsHarvested()) {
        refr = r.get();
      }
    }
    REQUIRE(refr != nullptr);
    REQUIRE(refr->GetPickupExtra().has_value());

    refr->Activate(ac);

    auto& entries = ac.GetInventory().entries;
    auto it = std::find_if(entries.begin(), entries.end(), [&](auto& e) {
      return e.baseId == piece.baseId;
    });
    REQUIRE(it != entries.end());
    REQUIRE(it->count == 1);
    REQUIRE(it->EqualExceptCount(piece));
  }
}

TEST_CASE("A key is dropped and picked up like any other thing",
          "[DropItemTest]")
{
  // Thornswood #7171: a KEYM was not an item to the server, so a key could
  // not be dropped, picked up or carried in a transaction, and Thornswood's
  // keys were MISC records sorted under Misc. KEYM
  // RiftenConfiscatedGoodsChestKey in Skyrim.esm.
  auto& partOne = GetPartOne();
  constexpr uint32_t ironDagger = 0x0001397E;
  constexpr uint32_t chestKey = 0x0010E7E6;
  DoConnect(partOne, 0);
  partOne.CreateActor(0xff000000, { 1, 2, 3 }, 0, 0x3c);
  partOne.SetUserActor(0, 0xff000000);
  MpActor& ac = partOne.worldState.GetFormAt<MpActor>(0xff000000);

  Inventory::ExtraData named;
  named.name = "Key to Breezehome";
  ac.RemoveAllItems();
  ac.AddItem(ironDagger, 1);
  ac.AddItems({ Inventory::Entry(chestKey, 1, named) });

  DoMessage(partOne, 0,
            nlohmann::json{ { "t", MsgType::DropItem },
                            { "baseId", chestKey },
                            { "count", 1 } });
  partOne.Tick();
  REQUIRE(ac.GetInventory().GetItemCount(chestKey) == 0);
  REQUIRE(ac.GetInventory().GetItemCount(ironDagger) == 1);

  MpObjectReference* refr = FindDrop(partOne, chestKey);
  REQUIRE(refr != nullptr);
  REQUIRE(refr->GetPickupExtra().has_value());
  REQUIRE(refr->GetPickupExtra()->name == named.name);

  refr->Activate(ac);
  auto& entries = ac.GetInventory().entries;
  auto it = std::find_if(entries.begin(), entries.end(),
                         [&](auto& e) { return e.baseId == chestKey; });
  REQUIRE(it != entries.end());
  REQUIRE(it->count == 1);
  REQUIRE(it->name == named.name);
}

TEST_CASE("Dropping the second of two titles puts that copy on the ground",
          "[DropItemTest][NamedDrop]")
{
  auto& p = GetPartOne();
  constexpr uint32_t base = 0x000AADB7; // a plain MISC from Skyrim.esm
  DoConnect(p, 0);
  p.CreateActor(0xff000000, { 1, 2, 3 }, 0, 0x3c);
  p.SetUserActor(0, 0xff000000);
  auto& actor = p.worldState.GetFormAt<MpActor>(0xff000000);
  Inventory::ExtraData first, second;
  first.name = "Café (book 123456789001)";
  second.name = "Café (book 123456789002)";
  actor.RemoveAllItems();
  actor.AddItems(
    { Inventory::Entry(base, 1, first), Inventory::Entry(base, 2, second) });
  const auto before = actor.GetInventory();

  // Take the same JSON-to-binary path as the client plugin.
  nlohmann::json message{ { "t", MsgType::DropNamedItem },
                          { "baseId", base },
                          { "count", 1 },
                          { "name", *second.name } };
  SLNet::BitStream packet;
  auto serializer = MessageSerializerFactory::CreateMessageSerializer();
  serializer->Serialize(message.dump().c_str(), packet);
  REQUIRE(packet.GetNumberOfBytesUsed() > 1);
  REQUIRE(packet.GetData()[1] == 44);
  PartOne::HandlePacket(&p, 0, Networking::PacketType::Message,
                        packet.GetData(), packet.GetNumberOfBytesUsed());
  p.Tick();
  auto* drop = FindDrop(p, base);
  REQUIRE(drop != nullptr);
  REQUIRE(drop->GetCount() == 1);
  REQUIRE(drop->GetPickupExtra().has_value());
  REQUIRE(drop->GetPickupExtra()->name == second.name);
  REQUIRE(actor.GetInventory().entries.size() == 2);
  REQUIRE(actor.GetInventory().entries[0] == Inventory::Entry(base, 1, first));
  REQUIRE(actor.GetInventory().entries[1] ==
          Inventory::Entry(base, 1, second));

  drop->Activate(actor);
  REQUIRE(actor.GetInventory() == before);
}

TEST_CASE("A drop takes a plain stack before a named one", "[DropItemTest]")
{
  auto& partOne = GetPartOne();
  constexpr uint32_t ironDagger = 0x0001397E;
  DoConnect(partOne, 0);
  partOne.CreateActor(0xff000000, { 1, 2, 3 }, 0, 0x3c);
  partOne.SetUserActor(0, 0xff000000);
  MpActor& ac = partOne.worldState.GetFormAt<MpActor>(0xff000000);

  Inventory::ExtraData named;
  named.name = "Named Dagger";
  ac.RemoveAllItems();
  ac.AddItems({ Inventory::Entry(ironDagger, 1, named) });
  ac.AddItems({ Inventory::Entry(ironDagger, 2) });

  DoMessage(partOne, 0,
            nlohmann::json{ { "t", MsgType::DropItem },
                            { "baseId", ironDagger },
                            { "count", 1 } });
  partOne.Tick();
  REQUIRE(ac.GetInventory().GetItemCount(ironDagger) == 2);
  auto& entries = ac.GetInventory().entries;
  REQUIRE(std::any_of(entries.begin(), entries.end(), [&](auto& e) {
    return e.baseId == ironDagger && e.name == named.name && e.count == 1;
  }));
}

TEST_CASE("A drop keeps its extra and its delete time across a restart",
          "[DropItemTest]")
{
  // Thornswood #3498: the timer and the extra used to live in memory only,
  // so a drop saved before a restart came back plain and stayed for good.
  constexpr uint32_t ironDagger = 0x0001397E;
  constexpr uint32_t ironHelmet = 0x00012E4D;
  Inventory::ExtraData worn;
  worn.health = 0.85f;
  worn.name = "Iron Helmet (85%)";
  const Inventory::Entry piece(ironHelmet, 1, worn);

  auto time = std::chrono::system_clock::now();
  PartOne server;
  server.AttachEspm(&GetEspmLoader());
  server.worldState.SetTimerClock([&] { return time; });
  DoConnect(server, 0);
  server.CreateActor(0xff000000, { 1, 2, 3 }, 0, 0x3c);
  server.SetUserActor(0, 0xff000000);
  MpActor& ac = server.worldState.GetFormAt<MpActor>(0xff000000);
  ac.RemoveAllItems();
  ac.AddItem(ironDagger, 1);
  ac.AddItems({ piece });

  DoMessage(server, 0,
            nlohmann::json{ { "t", MsgType::DropItem },
                            { "baseId", ironHelmet },
                            { "count", 1 } });
  server.Tick();
  MpObjectReference* refr = FindDrop(server, ironHelmet);
  REQUIRE(refr != nullptr);
  const uint32_t refrId = refr->GetFormId();

  const auto saved = ThroughJson(refr->GetChangeForm());
  REQUIRE(saved.pickupExtra.has_value());
  REQUIRE(saved.pickupExtra->name == worn.name);
  REQUIRE(saved.deleteDatetime ==
          static_cast<uint64_t>(
            std::chrono::duration_cast<std::chrono::milliseconds>(
              (time + std::chrono::seconds(120)).time_since_epoch())
              .count()));

  SECTION("A reference that was not dropped saves neither")
  {
    auto plain = refr->GetChangeForm();
    plain.pickupExtra = std::nullopt;
    plain.deleteDatetime = 0;
    const auto json = MpChangeForm::ToJson(plain);
    REQUIRE_FALSE(json.contains("pickupExtra"));
    REQUIRE_FALSE(json.contains("deleteDatetime"));
    const auto loaded = ThroughJson(plain);
    REQUIRE_FALSE(loaded.pickupExtra.has_value());
    REQUIRE(loaded.deleteDatetime == 0);
  }

  SECTION("Restarted before its time: still there, still the piece, then "
          "gone on time")
  {
    time += std::chrono::seconds(30);
    PartOne restarted;
    restarted.AttachEspm(&GetEspmLoader());
    restarted.worldState.SetTimerClock([&] { return time; });
    restarted.worldState.LoadChangeForm(saved,
                                        restarted.CreateFormCallbacks());
    auto& again = restarted.worldState.GetFormAt<MpObjectReference>(refrId);
    REQUIRE(again.GetPickupExtra().has_value());
    REQUIRE(again.GetPickupExtra()->name == worn.name);

    time += std::chrono::seconds(89);
    restarted.worldState.Tick();
    REQUIRE_FALSE(again.IsDeleted());

    time += std::chrono::seconds(2);
    restarted.worldState.Tick();
    REQUIRE(again.IsDeleted());
  }

  SECTION("Restarted before its time and picked up: the piece that was "
          "dropped")
  {
    PartOne restarted;
    restarted.AttachEspm(&GetEspmLoader());
    restarted.worldState.SetTimerClock([&] { return time; });
    restarted.worldState.LoadChangeForm(saved,
                                        restarted.CreateFormCallbacks());
    DoConnect(restarted, 0);
    restarted.CreateActor(0xff000000, { 1, 2, 3 }, 0, 0x3c);
    restarted.SetUserActor(0, 0xff000000);
    MpActor& picker = restarted.worldState.GetFormAt<MpActor>(0xff000000);
    picker.RemoveAllItems();
    restarted.worldState.GetFormAt<MpObjectReference>(refrId).Activate(
      picker);

    auto& entries = picker.GetInventory().entries;
    auto it = std::find_if(entries.begin(), entries.end(),
                           [&](auto& e) { return e.baseId == ironHelmet; });
    REQUIRE(it != entries.end());
    REQUIRE(it->count == 1);
    REQUIRE(it->EqualExceptCount(piece));
  }

  SECTION("Its time passed while the server was down: gone on the first "
          "tick")
  {
    time += std::chrono::minutes(10);
    PartOne restarted;
    restarted.AttachEspm(&GetEspmLoader());
    restarted.worldState.SetTimerClock([&] { return time; });
    restarted.worldState.LoadChangeForm(saved,
                                        restarted.CreateFormCallbacks());
    auto& again = restarted.worldState.GetFormAt<MpObjectReference>(refrId);
    restarted.worldState.Tick();
    REQUIRE(again.IsDeleted());
  }
}

TEST_CASE("Only the dropper is told a dropped item is theirs",
          "[DropItemTest]")
{
  // Thornswood #6718: the server places a dropped item and every client
  // spawned it with no owner, which in a shop reads as the shop's, so picking
  // your own clothes up in Belethor's was stealing. The dropper's client owns
  // it when it is told droppedByMe; nobody else's is told.
  constexpr uint32_t ironHelmet = 0x00012E4D;
  PartOne server;
  server.AttachEspm(&GetEspmLoader());
  DoConnect(server, 0);
  DoConnect(server, 1);
  server.CreateActor(0xff000000, { 1, 2, 3 }, 0, 0x3c);
  server.SetUserActor(0, 0xff000000);
  server.CreateActor(0xff000200, { 50, 2, 3 }, 0, 0x3c);
  server.SetUserActor(1, 0xff000200);
  MpActor& ac = server.worldState.GetFormAt<MpActor>(0xff000000);
  ac.RemoveAllItems();
  ac.AddItem(ironHelmet, 1);
  server.Messages().clear();

  DoMessage(server, 0,
            nlohmann::json{ { "t", MsgType::DropItem },
                            { "baseId", ironHelmet },
                            { "count", 1 } });
  server.Tick();
  MpObjectReference* refr = FindDrop(server, ironHelmet);
  REQUIRE(refr != nullptr);
  REQUIRE(refr->GetDroppedBy() == 0xff000000);
  const uint32_t refrId = refr->GetFormId();

  std::map<Networking::UserId, std::vector<nlohmann::json>> creates;
  for (const auto& message : server.Messages()) {
    if (message.j["t"] == MsgType::CreateActor &&
        message.j["refrId"].get<uint64_t>() == refrId) {
      creates[message.userId].push_back(message.j);
    }
  }
  REQUIRE(creates[0].size() == 1);
  REQUIRE(creates[1].size() == 1);
  REQUIRE(creates[0][0]["props"]["droppedByMe"] == true);
  const auto& other = creates[1][0];
  REQUIRE_FALSE(
    (other.contains("props") && other["props"].contains("droppedByMe")));

  SECTION("Whose it is is saved, and a reference nobody dropped saves none")
  {
    REQUIRE(ThroughJson(refr->GetChangeForm()).droppedBy == 0xff000000);
    auto plain = refr->GetChangeForm();
    plain.droppedBy = 0;
    REQUIRE_FALSE(MpChangeForm::ToJson(plain).contains("droppedBy"));
    REQUIRE(ThroughJson(plain).droppedBy == 0);
  }

  SECTION("After a restart the dropper is still told")
  {
    const auto saved = ThroughJson(refr->GetChangeForm());
    PartOne restarted;
    restarted.AttachEspm(&GetEspmLoader());
    restarted.worldState.LoadChangeForm(saved,
                                        restarted.CreateFormCallbacks());
    REQUIRE(restarted.worldState.GetFormAt<MpObjectReference>(refrId)
              .GetDroppedBy() == 0xff000000);
  }
}
