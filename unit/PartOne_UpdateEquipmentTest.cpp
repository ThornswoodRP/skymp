#include "TestUtils.hpp"

TEST_CASE("UpdateEquipment", "[PartOne]")
{

  PartOne partOne;

  DoConnect(partOne, 0);
  partOne.CreateActor(0xff000ABC, { 1.f, 2.f, 3.f }, 180.f, 0x3c);
  partOne.SetUserActor(0, 0xff000ABC);
  GiveStoredAppearance(partOne.worldState.GetFormAt<MpActor>(0xff000ABC));
  DoMessage(partOne, 0, jEquipment);
  partOne.Messages().clear();

  DoConnect(partOne, 1);
  partOne.CreateActor(0xffABCABC, { 11.f, 22.f, 33.f }, 180.f, 0x3c);
  partOne.SetUserActor(1, 0xffABCABC);

  // createActor should contain equipment, numbered by the record (#6746)
  auto first = jEquipment["data"];
  first["numChanges"] = 1;
  auto res = FindRefrMessageIdx<CreateActorMessage>(partOne, 0);
  REQUIRE(res.filteredMessages.size() == 1);
  REQUIRE(res.filteredMessages[0].equipment.has_value());
  REQUIRE(res.filteredMessages[0].equipment->ToJson().dump() == first.dump());

  partOne.Messages().clear();

  DoMessage(partOne, 0, jEquipment);

  auto second = jEquipment["data"];
  second["numChanges"] = 2;
  REQUIRE(partOne.Messages().size() == 2);
  REQUIRE(std::find_if(
            partOne.Messages().begin(), partOne.Messages().end(), [&](auto m) {
              return m.j["t"] == MsgType::UpdateEquipment && m.j["idx"] == 0 &&
                m.reliable && m.userId == 1 && m.j["data"] == second;
            }) != partOne.Messages().end());
  REQUIRE(std::find_if(
            partOne.Messages().begin(), partOne.Messages().end(), [&](auto m) {
              return m.j["t"] == MsgType::UpdateEquipment && m.j["idx"] == 0 &&
                m.reliable && m.userId == 0 && m.j["data"] == second;
            }) != partOne.Messages().end());
}

namespace {
std::vector<uint32_t> NumbersSentTo(PartOne& partOne, Networking::UserId user)
{
  std::vector<uint32_t> numbers;
  for (auto& m : partOne.Messages()) {
    if (m.j["t"] == MsgType::UpdateEquipment && m.j["idx"] == 0 &&
        m.userId == user) {
      numbers.push_back(m.j["data"]["numChanges"].get<uint32_t>());
    }
  }
  partOne.Messages().clear();
  return numbers;
}
}

TEST_CASE("Thornswood #6746: every outfit change gets the record's next "
          "number, whatever the game counted",
          "[PartOne][6746]")
{
  PartOne partOne;
  DoConnect(partOne, 0);
  partOne.CreateActor(0xff000ABC, { 1.f, 2.f, 3.f }, 180.f, 0x3c);
  partOne.SetUserActor(0, 0xff000ABC);
  auto& owner = partOne.worldState.GetFormAt<MpActor>(0xff000ABC);
  GiveStoredAppearance(owner);
  DoConnect(partOne, 1);
  partOne.CreateActor(0xffABCABC, { 11.f, 22.f, 33.f }, 180.f, 0x3c);
  partOne.SetUserActor(1, 0xffABCABC);
  GiveStoredAppearance(partOne.worldState.GetFormAt<MpActor>(0xffABCABC));
  partOne.Messages().clear();

  auto gameSends = [&](uint32_t gameNumber) {
    auto j = jEquipment;
    j["data"]["numChanges"] = gameNumber;
    DoMessage(partOne, 0, j);
  };

  // The game's first change.
  gameSends(1);
  REQUIRE(owner.GetEquipment().numChanges == 1);
  REQUIRE(NumbersSentTo(partOne, 1) == std::vector<uint32_t>{ 1 });

  // A change the server makes (a worn piece leaving the pack, a gamemode
  // write) takes the record's next number ...
  owner.ReplaceEquipment(owner.GetEquipment());
  REQUIRE(NumbersSentTo(partOne, 1) == std::vector<uint32_t>{ 2 });

  // ... and the game's next change, which the game counts as its second,
  // is the record's third, so a viewer holding 2 still puts it on. On main
  // on 29 Nov both were stored as 2.
  gameSends(2);
  REQUIRE(owner.GetEquipment().numChanges == 3);
  REQUIRE(NumbersSentTo(partOne, 1) == std::vector<uint32_t>{ 3 });

  // A relog: the game counts from 1 again, the record goes on.
  gameSends(1);
  gameSends(2);
  REQUIRE(owner.GetEquipment().numChanges == 5);
  REQUIRE(NumbersSentTo(partOne, 1) == std::vector<uint32_t>{ 4, 5 });
}

// THORNSWOOD #2262. onEquipItemAttempt: the gamemode refuses one item and the
// rest of the update stands.
#include "PartOneListener.h"
#include "gamemode_events/GameModeEvent.h"
#include <set>
#include "TestFormIds.h"

namespace {
class RefuseEquipItems : public PartOneListener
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
    if (event.GetName() != std::string("onEquipItemAttempt")) {
      return true;
    }
    auto args = nlohmann::json::parse(event.GetArgumentsJsonArray());
    asked.push_back(args.at(1).get<uint32_t>());
    return refuse.count(args.at(1).get<uint32_t>()) == 0;
  }

  std::set<uint32_t> refuse;
  std::vector<uint32_t> asked;
};

constexpr uint32_t kClub = 0x000a1b2c;

nlohmann::json EquipTwo(bool clubWorn, bool swordWorn)
{
  auto j = jEquipment;
  j["data"]["inv"]["entries"] = nlohmann::json::array(
    { { { "baseId", kClub }, { "count", 1 }, { "worn", clubWorn } },
      { { "baseId", kSword }, { "count", 1 }, { "worn", swordWorn } } });
  return j;
}

Inventory::Worn WornOf(MpActor& actor, uint32_t baseId)
{
  for (const auto& entry : actor.GetEquipment().inv.entries) {
    if (entry.baseId == baseId) {
      return entry.GetWorn();
    }
  }
  return Inventory::Worn::None;
}

bool HasEntry(MpActor& actor, uint32_t baseId)
{
  for (const auto& entry : actor.GetEquipment().inv.entries) {
    if (entry.baseId == baseId) {
      return true;
    }
  }
  return false;
}

size_t UnequipSnippetsFor(PartOne& partOne, uint32_t baseId)
{
  partOne.Tick();
  size_t n = 0;
  for (auto& m : partOne.Messages()) {
    if (m.j["t"] == MsgType::SpSnippet && m.j["function"] == "UnequipItem" &&
        m.userId == 0 && m.j["arguments"][0]["formId"] == baseId) {
      n++;
    }
  }
  return n;
}

struct EquipFixture
{
  EquipFixture()
  {
    partOne.worldState.equipmentSlotCheckEnabled = false;
    DoConnect(partOne, 0);
    partOne.CreateActor(0xff000ABC, { 1.f, 2.f, 3.f }, 180.f, 0x3c);
    partOne.SetUserActor(0, 0xff000ABC);
    GiveStoredAppearance(partOne.worldState.GetFormAt<MpActor>(0xff000ABC));
    DoConnect(partOne, 1);
    partOne.CreateActor(0xffABCABC, { 11.f, 22.f, 33.f }, 180.f, 0x3c);
    partOne.SetUserActor(1, 0xffABCABC);
    actor().AddItem(kClub, 1);
    actor().AddItem(kSword, 1);
    partOne.AddListener(gamemode);
    gamemode->refuse.insert(kClub);
    partOne.Messages().clear();
  }
  MpActor& actor() { return partOne.worldState.GetFormAt<MpActor>(0xff000ABC); }

  PartOne partOne;
  std::shared_ptr<RefuseEquipItems> gamemode =
    std::make_shared<RefuseEquipItems>();
};
}

TEST_CASE("onEquipItemAttempt is off by default", "[PartOne][2262]")
{
  EquipFixture f;
  REQUIRE(f.partOne.worldState.equipItemAttemptEnabled == false);

  DoMessage(f.partOne, 0, EquipTwo(true, true));

  REQUIRE(f.gamemode->asked.empty());
  REQUIRE(WornOf(f.actor(), kClub) != Inventory::Worn::None);
  REQUIRE(UnequipSnippetsFor(f.partOne, kClub) == 0);
}

TEST_CASE("A refused item alone is taken off; the rest of the update stands",
          "[PartOne][2262]")
{
  EquipFixture f;
  f.partOne.worldState.equipItemAttemptEnabled = true;

  // A first update after spawning, the login path: nothing is on the
  // server's record yet, and the game put both back on.
  DoMessage(f.partOne, 0, EquipTwo(true, true));

  REQUIRE(f.gamemode->asked.size() == 2);
  // Kept in the pack, not worn; the sword stays in hand.
  REQUIRE(HasEntry(f.actor(), kClub));
  REQUIRE(WornOf(f.actor(), kClub) == Inventory::Worn::None);
  REQUIRE(WornOf(f.actor(), kSword) != Inventory::Worn::None);
  // The owner's game is told to take it off, once.
  REQUIRE(UnequipSnippetsFor(f.partOne, kClub) == 1);
  REQUIRE(UnequipSnippetsFor(f.partOne, kSword) == 0);
  // The neighbour sees what was stored, never the club in hand.
  bool neighbourSawStored = false;
  for (auto& m : f.partOne.Messages()) {
    if (m.j["t"] == MsgType::UpdateEquipment && m.userId == 1) {
      for (auto& e : m.j["data"]["inv"]["entries"]) {
        if (e["baseId"] == kClub) {
          REQUIRE((!e.contains("worn") || e["worn"] == false));
          neighbourSawStored = true;
        }
      }
    }
  }
  REQUIRE(neighbourSawStored);
}

TEST_CASE("An allowed item is stored and forwarded as the client sent it",
          "[PartOne][2262]")
{
  EquipFixture f;
  f.partOne.worldState.equipItemAttemptEnabled = true;
  f.gamemode->refuse.clear();

  auto j = EquipTwo(true, true);
  DoMessage(f.partOne, 0, j);
  // Numbered by the record, not the game (#6746).
  j["data"]["numChanges"] = 1;

  REQUIRE(f.gamemode->asked.size() == 2);
  REQUIRE(WornOf(f.actor(), kClub) != Inventory::Worn::None);
  REQUIRE(UnequipSnippetsFor(f.partOne, kClub) == 0);
  REQUIRE(std::find_if(f.partOne.Messages().begin(),
                       f.partOne.Messages().end(), [&](auto m) {
                         return m.j["t"] == MsgType::UpdateEquipment &&
                           m.userId == 1 && m.j["data"] == j["data"];
                       }) != f.partOne.Messages().end());
}

TEST_CASE("An item already worn on the server's record is not asked again",
          "[PartOne][2262]")
{
  EquipFixture f;
  f.partOne.worldState.equipItemAttemptEnabled = true;
  f.gamemode->refuse.clear();

  DoMessage(f.partOne, 0, EquipTwo(false, true));
  REQUIRE(f.gamemode->asked == std::vector<uint32_t>{ kSword });

  // Now the club refused: putting it on asks about the club only, and the
  // sword, already on, is neither asked about nor taken off.
  f.gamemode->refuse.insert(kClub);
  f.partOne.Messages().clear();
  DoMessage(f.partOne, 0, EquipTwo(true, true));
  REQUIRE(f.gamemode->asked == std::vector<uint32_t>{ kSword, kClub });
  REQUIRE(WornOf(f.actor(), kSword) != Inventory::Worn::None);
  REQUIRE(WornOf(f.actor(), kClub) == Inventory::Worn::None);
  REQUIRE(UnequipSnippetsFor(f.partOne, kClub) == 1);
}

PartOne& GetPartOne();

TEST_CASE("An authoritative list gates every spell equipment slot",
          "[authoritative-spells][espm]")
{
  auto& p = GetPartOne();
  const auto oldCheck = p.worldState.equipmentSpellCheckEnabled;
  p.worldState.equipmentSpellCheckEnabled = false;
  for (const auto* slot : { "leftSpell", "rightSpell", "voiceSpell",
                            "instantSpell" }) {
    DYNAMIC_SECTION(slot) {
      DoConnect(p, 0);
      constexpr uint32_t id = 0xff000a97;
      p.CreateActor(id, { 0, 0, 0 }, 0, 0x3c);
      p.SetUserActor(0, id);
      auto& actor = p.worldState.GetFormAt<MpActor>(id);
      auto appearance = jAppearance["data"];
      appearance["raceId"] = 0x13746;
      GiveStoredAppearance(actor, appearance);
      actor.SetPropertyValueDump("_skympAuthoritativeSpells", "true", false,
                                  false);
      auto update = jEquipment;
      update["data"][slot] = 0x12fcd;
      DoMessage(p, 0, update);
      const auto refused = actor.GetEquipment().ToJson()[slot];
      actor.AddSpell(0x12fcd);
      update["data"]["numChanges"] = 1;
      DoMessage(p, 0, update);
      const auto allowed = actor.GetEquipment().ToJson()[slot];
      p.DestroyActor(id);
      DoDisconnect(p, 0);
      REQUIRE(refused.is_null());
      REQUIRE(allowed == 0x12fcd);
    }
  }
  p.worldState.equipmentSpellCheckEnabled = oldCheck;
}

TEST_CASE("Thornswood #6746: the outfit log line names only what is worn",
          "[Equipment][6746]")
{
  Equipment eq;
  Inventory::Entry cuirass(0x13961, 1);
  cuirass.SetWorn(Inventory::Worn::Right);
  Inventory::Entry carried(0x12eb7, 1);
  Inventory::Entry shield(0x12eb6, 1);
  shield.SetWorn(Inventory::Worn::Left);
  eq.inv.entries = { cuirass, carried, shield };
  eq.rightSpell = 0x12fcd;

  REQUIRE(eq.WornList() == "[13961,12eb6L] right=12fcd");
  REQUIRE(Equipment().WornList() == "[]");
}

extern espm::Loader& GetEspmLoader();

TEST_CASE("Worn armour does not interrupt the dual-wield equipment update",
          "[PartOne][espm][9364]")
{
  PartOne server;
  server.AttachEspm(&GetEspmLoader());
  server.worldState.equipmentSlotCheckEnabled = false;
  constexpr uint32_t id = 0xff000abc;
  constexpr uint32_t tunic = 0x1be1a;
  constexpr uint32_t shield = 0x12eb6;
  DoConnect(server, 0);
  server.CreateActor(id, {1, 1, 1}, 0, 0x3c, 42);
  server.SetUserActor(0, id);
  auto& actor = server.worldState.GetFormAt<MpActor>(id);
  GiveStoredAppearance(actor);
  actor.AddItem(tunic, 1);
  actor.AddItem(shield, 1);
  actor.AddItem(kSword, 1);
  actor.AddItem(kIronDagger, 2);
  actor.SetPropertyValueDump("thornswoodCharacter", R"({"unlocks":{}})",
                             false, false);
  REQUIRE_FALSE(actor.HasSkillUnlock("dual"));

  auto report = [&](Inventory equipment) {
    auto update = jEquipment;
    update["data"]["inv"] = equipment.ToJson();
    const auto before = actor.GetEquipment().numChanges;
    DoMessage(server, 0, update);
    REQUIRE(actor.GetEquipment().numChanges == before + 1);
  };
  auto worn = [](uint32_t item, Inventory::Worn hand) {
    Inventory::Entry entry(item, 1);
    entry.SetWorn(hand);
    return entry;
  };
  Inventory outfit;
  outfit.entries = { worn(tunic, Inventory::Worn::Right) };
  report(outfit);
  REQUIRE(WornOf(actor, tunic) == Inventory::Worn::Right);

  outfit.entries.push_back(worn(kSword, Inventory::Worn::Right));
  outfit.entries.push_back(worn(shield, Inventory::Worn::Left));
  report(outfit);
  REQUIRE(WornOf(actor, shield) == Inventory::Worn::Left);
  REQUIRE(WornOf(actor, kSword) == Inventory::Worn::Right);

  outfit.entries.back() = worn(kIronDagger, Inventory::Worn::Left);
  report(outfit);
  REQUIRE(WornOf(actor, tunic) == Inventory::Worn::Right);
  REQUIRE(WornOf(actor, kSword) == Inventory::Worn::Right);
  REQUIRE(WornOf(actor, kIronDagger) == Inventory::Worn::None);

  actor.SetPropertyValueDump("thornswoodCharacter",
                             R"({"unlocks":{"dual":1}})", false, false);
  REQUIRE(actor.HasSkillUnlock("dual"));
  report(outfit);
  REQUIRE(WornOf(actor, tunic) == Inventory::Worn::Right);
  REQUIRE(WornOf(actor, kSword) == Inventory::Worn::Right);
  REQUIRE(WornOf(actor, kIronDagger) == Inventory::Worn::Left);
}
