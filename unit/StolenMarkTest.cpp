// Thornswood #9080. Items were marked stolen wrongly, or not at all: the
// server kept no owner on a pack item, so the game's own mark (or the lack
// of it) was all there was, and it was lost at every login. The server now
// works out whose an item is at each take and pickup
// (MpObjectReference::OwnerOfTaken), keeps it on the entry
// (Inventory::ExtraData::owner), and tells the gamemode.
#include "TestUtils.hpp"
#include <algorithm>
#include <catch2/catch_all.hpp>

#include "Messages.h"
#include "MpObjectReference.h"
#include "PartOne.h"
#include "TestFormIds.h"
#include "libespm/GroupUtils.h"

PartOne& GetPartOne();
extern espm::Loader& GetEspmLoader();

namespace {
// Hulda, who keeps the Bannered Mare: an NPC_ of Skyrim.esm.
constexpr uint32_t kHulda = 0x1a67e;

Inventory::ExtraData OwnedBy(uint32_t owner)
{
  Inventory::ExtraData extra;
  extra.owner = owner;
  return extra;
}

class TakeArgsHeard : public FakeListener
{
public:
  bool OnMpApiEvent(const GameModeEvent& event) override
  {
    const std::string name = event.GetName();
    if (name == "onTakeItem" || name == "onPutItem" ||
        name == "onPickUpItem") {
      args[name].push_back(
        nlohmann::json::parse(event.GetArgumentsJsonArray()));
    }
    return true;
  }

  std::map<std::string, std::vector<nlohmann::json>> args;
};

void Unlisten(PartOne& p, const std::shared_ptr<TakeArgsHeard>& heard)
{
  auto& ls = p.worldState.listeners;
  ls.erase(std::remove(ls.begin(), ls.end(), heard), ls.end());
}

const Inventory::Entry* StackOf(const Inventory& inv, uint32_t baseId,
                                std::optional<uint32_t> owner)
{
  for (auto& entry : inv.entries) {
    if (entry.baseId == baseId && entry.owner == owner) {
      return &entry;
    }
  }
  return nullptr;
}
}

TEST_CASE("Stolen goods stack apart, and are spent after the holder's own",
          "[Thornswood9080]")
{
  Inventory inv;
  inv.AddItem(kGold, 5);
  inv.AddItems({ { kGold, 3, OwnedBy(kHulda) } });
  REQUIRE(inv.entries.size() == 2);
  REQUIRE(inv.GetItemCount(kGold) == 8);

  // Eating or crafting names an item by what it is: the holder's own first,
  // then what was stolen.
  auto taken = inv.ResolveRemoval({ { kGold, 6 } });
  REQUIRE(taken.size() == 2);
  REQUIRE(taken[0] == Inventory::Entry(kGold, 5));
  REQUIRE(taken[1] == Inventory::Entry(kGold, 1, OwnedBy(kHulda)));

  // A stolen stack asked for by its owner takes only from that stack.
  REQUIRE_THROWS(inv.ResolveRemoval({ { kGold, 4, OwnedBy(kHulda) } }));
}

TEST_CASE("A client's mark names a stack, never an owner", "[Thornswood9080]")
{
  Inventory inv;
  inv.AddItem(kGold, 5);
  inv.AddItems({ { kGold, 3, OwnedBy(0xff000123) } });

  // The client's game names a person by a form of its own.
  const auto asked = inv.MatchClientStack({ kGold, 2, OwnedBy(0xff0000aa) });
  REQUIRE(asked == Inventory::Entry(kGold, 2, OwnedBy(0xff000123)));

  // Plain is plain.
  REQUIRE(inv.MatchClientStack({ kGold, 2 }) == Inventory::Entry(kGold, 2));

  // Plain where only a stolen stack holds enough: that stack.
  REQUIRE(inv.MatchClientStack({ kGold, 6 }).count == 6);
  Inventory stolenOnly;
  stolenOnly.AddItems({ { kGold, 3, OwnedBy(kHulda) } });
  REQUIRE(stolenOnly.MatchClientStack({ kGold, 2 }) ==
          Inventory::Entry(kGold, 2, OwnedBy(kHulda)));
}

TEST_CASE("What another person dropped is stolen when picked up",
          "[Thornswood9080][espm]")
{
  auto& p = GetPartOne();
  auto heard = std::make_shared<TakeArgsHeard>();
  p.AddListener(heard);
  DoConnect(p, 0);
  p.CreateActor(0xff000000, { 1, 2, 3 }, 0, 0x3c);
  p.SetUserActor(0, 0xff000000);
  auto& ac = p.worldState.GetFormAt<MpActor>(0xff000000);
  ac.RemoveAllItems();

  static uint32_t nextId = 0xff000600;
  const uint32_t goldId = nextId++;
  p.worldState.AddForm(
    std::make_unique<MpObjectReference>(
      LocationalData{ { 1, 2, 3 }, {}, FormDesc::Tamriel() },
      p.CreateFormCallbacks(), kGold, "MISC"),
    goldId);
  auto& gold = p.worldState.GetFormAt<MpObjectReference>(goldId);
  gold.SetCount(10);

  SECTION("dropped by another person")
  {
    gold.SetDroppedBy(0xff000200);
    gold.Activate(ac);
    REQUIRE(StackOf(ac.GetInventory(), kGold, 0xff000200));
    REQUIRE(heard->args["onPickUpItem"].size() == 1);
    REQUIRE(heard->args["onPickUpItem"][0][5] == 0xff000200);
  }

  SECTION("dropped by the one who picks it up")
  {
    gold.SetDroppedBy(0xff000000);
    gold.Activate(ac);
    REQUIRE(StackOf(ac.GetInventory(), kGold, std::nullopt));
    REQUIRE(heard->args["onPickUpItem"][0][5] == 0);
  }

  SECTION("the gamemode says it is nobody's")
  {
    gold.SetOwner(0);
    gold.Activate(ac);
    REQUIRE(StackOf(ac.GetInventory(), kGold, std::nullopt));
    REQUIRE(heard->args["onPickUpItem"][0][5] == 0);
  }

  SECTION("dropped by another person where the gamemode names an owner")
  {
    // A person's drop stays theirs in a house somebody else holds.
    gold.SetOwner(0xff000000);
    gold.SetDroppedBy(0xff000200);
    gold.Activate(ac);
    REQUIRE(StackOf(ac.GetInventory(), kGold, 0xff000200));
  }

  SECTION("the gamemode says it is an NPC's")
  {
    gold.SetOwner(kHulda);
    REQUIRE(gold.GetOwnerSet() == kHulda);
    gold.Activate(ac);
    REQUIRE(StackOf(ac.GetInventory(), kGold, kHulda));
    REQUIRE(heard->args["onPickUpItem"][0][5] == kHulda);
  }

  SECTION("stolen goods dropped stay stolen")
  {
    gold.SetPickupExtra(OwnedBy(kHulda));
    gold.SetDroppedBy(0xff000000);
    gold.Activate(ac);
    REQUIRE(StackOf(ac.GetInventory(), kGold, kHulda));
  }

  DoDisconnect(p, 0);
  p.DestroyActor(0xff000000);
  Unlisten(p, heard);
}

TEST_CASE("What a pickpocket takes is stolen from the person, until they "
          "have it back",
          "[Thornswood9080][espm]")
{
  auto& p = GetPartOne();
  auto heard = std::make_shared<TakeArgsHeard>();
  p.AddListener(heard);
  constexpr uint32_t kThief = 0xff000b20, kMark = 0xff000b21;
  DoConnect(p, 0);
  p.CreateActor(kThief, { 0, 0, 0 }, 0, 0x3c, 1);
  p.SetUserActor(0, kThief);
  p.CreateActor(kMark, { 100, 0, 0 }, 0, 0x3c, 2);
  auto& thief = p.worldState.GetFormAt<MpActor>(kThief);
  auto& mark = p.worldState.GetFormAt<MpActor>(kMark);
  thief.RemoveAllItems();
  mark.RemoveAllItems();
  mark.AddItem(kGold, 10);

  thief.SetAnimationVariableBool(AnimationVariableBool::kVariable_IsSneaking,
                                 true);
  mark.Activate(thief);
  mark.TakeItem(thief, { kGold, 3 });

  REQUIRE(StackOf(thief.GetInventory(), kGold, kMark));
  REQUIRE(thief.GetInventory().GetItemCount(kGold) == 3);
  REQUIRE(heard->args["onTakeItem"].size() == 1);
  REQUIRE(heard->args["onTakeItem"][0][4] == kMark);

  // The mark takes it back off the thief's body: theirs again.
  mark.RemoveItems({ { kGold, 7 } });
  REQUIRE(mark.GetInventory().IsEmpty());
  thief.RemoveItems(
    { { kGold, 3, OwnedBy(kMark) } }, &mark, [&](Inventory::Entry& arriving) {
      const auto owner = thief.OwnerOfTaken(arriving, mark, false);
      arriving.owner = owner ? std::optional<uint32_t>(owner) : std::nullopt;
    });
  REQUIRE(mark.GetInventory() == Inventory().AddItem(kGold, 3));

  DoDisconnect(p, 0);
  p.DestroyActor(kThief);
  p.DestroyActor(kMark);
  Unlisten(p, heard);
}

TEST_CASE("An owned barrel's goods are stolen, and what a person puts in "
          "it stays theirs",
          "[Thornswood9080][espm]")
{
  auto& p = GetPartOne();
  auto heard = std::make_shared<TakeArgsHeard>();
  p.AddListener(heard);
  const uint32_t refrId = 0x20570; // BarrelFood01 in Whiterun
  auto& ref = p.worldState.GetFormAt<MpObjectReference>(refrId);
  ref.SetOwner(kHulda);

  DoConnect(p, 0);
  p.CreateActor(0xff000000, { 21272.0000, -7816.0000, -3608.0000 }, 0,
                0x1a26f);
  p.SetUserActor(0, 0xff000000);
  auto& actor = p.worldState.GetFormAt<MpActor>(0xff000000);
  actor.RemoveAllItems();
  ref.SetChanceNoneOverride(0);
  ref.Activate(actor);
  REQUIRE(ref.GetInventory().GetTotalItemCount() > 0);

  // What the barrel holds is Hulda's.
  const auto food = ref.GetInventory().entries[0];
  REQUIRE(!food.owner);
  ref.TakeItem(actor, { food.baseId, 1 });
  REQUIRE(StackOf(actor.GetInventory(), food.baseId, kHulda));
  REQUIRE(heard->args["onTakeItem"].back()[4] == kHulda);

  // A sword of the person's own goes in as theirs, and comes back plain.
  actor.AddItem(kSword, 1);
  DoMessage(p, 0,
            { { "t", MsgType::PutItem },
              { "baseId", kSword },
              { "count", 1 },
              { "target", refrId } });
  REQUIRE(StackOf(ref.GetInventory(), kSword, 0xff000000));
  DoMessage(p, 0,
            { { "t", MsgType::TakeItem },
              { "baseId", kSword },
              { "count", 1 },
              { "target", refrId } });
  REQUIRE(StackOf(actor.GetInventory(), kSword, std::nullopt));
  REQUIRE(heard->args["onTakeItem"].back()[4] == 0);

  // Both events say which stack it was: a named sword is told from a plain
  // one of the same kind.
  Inventory::ExtraData named;
  named.name = "Dawnfang";
  actor.AddItems({ Inventory::Entry(kSword, 1, named) });
  DoMessage(p, 0,
            { { "t", MsgType::PutItem },
              { "baseId", kSword },
              { "count", 1 },
              { "name", "Dawnfang" },
              { "target", refrId } });
  REQUIRE(heard->args["onPutItem"].front()[4] ==
          nlohmann::json{ { "baseId", kSword }, { "count", 1 } });
  REQUIRE(heard->args["onPutItem"].back()[4] ==
          nlohmann::json{
            { "baseId", kSword }, { "count", 1 }, { "name", "Dawnfang" } });
  DoMessage(p, 0,
            { { "t", MsgType::TakeItem },
              { "baseId", kSword },
              { "count", 1 },
              { "name", "Dawnfang" },
              { "target", refrId } });
  REQUIRE(heard->args["onTakeItem"].back()[5]["name"] == "Dawnfang");

  // The stolen food put back is still Hulda's, and taken again still
  // stolen: the client's game says only that it is marked.
  DoMessage(p, 0,
            { { "t", MsgType::PutItem },
              { "baseId", food.baseId },
              { "count", 1 },
              { "owner", 0xff0000aa },
              { "target", refrId } });
  REQUIRE(!StackOf(actor.GetInventory(), food.baseId, kHulda));
  REQUIRE(StackOf(ref.GetInventory(), food.baseId, kHulda));

  // The gamemode says the barrel is nobody's: its goods are free.
  ref.SetOwner(0);
  const auto other = ref.GetInventory().entries[0];
  if (!other.owner) {
    ref.TakeItem(actor, { other.baseId, 1 });
    REQUIRE(heard->args["onTakeItem"].back()[4] == 0);
  }

  DoDisconnect(p, 0);
  p.DestroyActor(0xff000000);
  Unlisten(p, heard);
}

TEST_CASE("A reference in an owned room belongs to the room's owner",
          "[Thornswood9080][espm]")
{
  auto& br = GetEspmLoader().GetBrowser();
  espm::CompressedFieldsCache cache;
  auto& p = GetPartOne();

  // Skyrim.esm's own ids are the load order's (index 0).
  const auto& refrs = *br.GetRecordsByType("REFR").at(0);
  uint32_t inRoom = 0, roomOwner = 0, ownOwner = 0, withOwn = 0;
  for (auto record : refrs) {
    auto refr = espm::Convert<espm::REFR>(record);
    if (!refr) {
      continue;
    }
    auto data = refr->GetData(cache);
    auto base = br.LookupById(data.baseId);
    if (!base.rec || base.rec->GetType() != "MISC") {
      continue;
    }
    if (data.ownerFaction) {
      if (!withOwn) {
        withOwn = refr->GetId();
        ownOwner = data.ownerFaction;
      }
      continue;
    }
    if (inRoom) {
      continue;
    }
    auto cell = espm::Convert<espm::CELL>(
      br.LookupById(espm::GetWorldOrCell(br, record)).rec);
    if (cell && cell->GetData(cache).ownerId) {
      inRoom = refr->GetId();
      roomOwner = cell->GetData(cache).ownerId;
    }
    if (inRoom && withOwn) {
      break;
    }
  }
  UNSCOPED_INFO("in an owned room " << std::hex << inRoom << " owned by "
                                    << roomOwner << "; owned itself "
                                    << withOwn << " by " << ownOwner);
  REQUIRE(inRoom);
  REQUIRE(withOwn);

  auto& a = p.worldState.GetFormAt<MpObjectReference>(inRoom);
  REQUIRE(a.OwnerOfThis(false) == roomOwner);
  auto& b = p.worldState.GetFormAt<MpObjectReference>(withOwn);
  REQUIRE(b.OwnerOfThis(false) == ownOwner);

  // The gamemode's word comes first, and going back is the load order's.
  a.SetOwner(0);
  REQUIRE(a.OwnerOfThis(false) == 0);
  a.SetOwner(std::nullopt);
  REQUIRE(a.OwnerOfThis(false) == roomOwner);
}
