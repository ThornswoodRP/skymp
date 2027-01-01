// Thornswood #9062. Every person's game kept its own copy of each lock: two
// people at one locked chest each found it locked, a lock one of them picked
// stayed shut for the other, and nothing was kept over a restart. The server
// now keeps each lock, from the one the plugin places (REFR XLOC), tells
// every game near it, refuses a press on a shut lock, and opens it when a
// person's game says it opened there and they could have opened it.
//
// The references are the masters' own, measured in Skyrim.esm: no later
// master overrides any of them.
#include "TestUtils.hpp"
#include <algorithm>
#include <catch2/catch_all.hpp>
#include <chrono>

#include "MpChangeForms.h"
#include "MpObjectReference.h"
#include "PartOne.h"
#include "script_classes/PapyrusObjectReference.h"
#include <simdjson.h>
#include <string>
#include <vector>

PartOne& GetPartOne();
extern espm::Loader& GetEspmLoader();

// Everything here is in the file's own namespace: the tests are compiled
// eight files to one (cmake/thornswood_unity_build.cmake).
namespace LockTest {
namespace {

constexpr uint32_t kLockpick = 0xa;

// TreasBanditChest in FortNeugrad02: level 50, no key.
constexpr uint32_t kBanditChest = 0x5844f;
constexpr uint32_t kFortNeugrad = 0x1ce8a;
// TreasBanditChest in WinterholdKorirshouse: level 75, its key 0x9e28e.
constexpr uint32_t kKorirChest = 0xddc47;
constexpr uint32_t kKorirKey = 0x9e28e;
constexpr uint32_t kKorirHouse = 0x13812;
// FFRiften04IngunChest in RiftenElgrimsElixirs: Requires Key (255), its key
// 0x3c590.
constexpr uint32_t kIngunChest = 0x16db7;
constexpr uint32_t kIngunKey = 0x3c590;
constexpr uint32_t kElgrims = 0x16bce;
// WRJailDoor01 in WhiterunDragonsreachBasement: Requires Key, no key named.
constexpr uint32_t kJailDoor = 0xa7615;
constexpr uint32_t kDragonsreachBasement = 0x4a376;
// WHDoor01, the load door between WindhelmNiranyesHouse and its basement:
// the plugin puts the level 50 lock on the house's half only.
constexpr uint32_t kNiranyeHouseDoor = 0xeccdb;
constexpr uint32_t kNiranyeBasementDoor = 0x168fe;
// PlayerHouseChest in WhiterunBreezehome: no lock.
constexpr uint32_t kBreezehomeChest = 0xf3922;

MpChangeForm ThroughJson(const MpChangeForm& changeForm)
{
  simdjson::dom::parser parser;
  const std::string dump = MpChangeForm::ToJson(changeForm).dump();
  simdjson::dom::element element = parser.parse(dump).value();
  return MpChangeForm::JsonToChangeForm(element);
}

// Every isLocked a user was sent about a reference, oldest first.
std::vector<std::string> LockNews(PartOne& p, Networking::UserId userId,
                                  uint32_t refrId)
{
  std::vector<std::string> res;
  for (auto& m : p.Messages()) {
    if (m.userId == userId &&
        m.j.value("t", -1) == static_cast<int>(MsgType::UpdateProperty) &&
        m.j.value("propName", "") == "isLocked" &&
        m.j.value("refrId", 0u) == refrId) {
      res.push_back(m.j.at("dataDump").get<std::string>());
    }
  }
  return res;
}

// A person beside a reference, in its cell.
MpActor& PersonAt(PartOne& p, Networking::UserId userId, uint32_t actorId,
                  MpObjectReference& refr, uint32_t cell, float offset)
{
  DoConnect(p, userId);
  p.CreateActor(actorId, refr.GetPos() + NiPoint3{ offset, 0, 0 }, 0, cell);
  p.SetUserActor(userId, actorId);
  auto& actor = p.worldState.GetFormAt<MpActor>(actorId);
  actor.RemoveAllItems();
  return actor;
}

void Press(PartOne& p, Networking::UserId userId, uint32_t refrId,
           bool openedLock = false)
{
  nlohmann::json data = { { "caster", 0x14 },
                          { "target", refrId },
                          { "isSecondActivation", false } };
  if (openedLock) {
    data["openedLock"] = true;
  }
  DoMessage(p, userId,
            nlohmann::json{ { "t", MsgType::Activate }, { "data", data } });
}

void OpenLock(PartOne& p, Networking::UserId userId, uint32_t refrId)
{
  DoMessage(
    p, userId,
    nlohmann::json{ { "t", MsgType::OpenLock }, { "refrId", refrId } });
}

void Leave(PartOne& p, Networking::UserId userId, uint32_t actorId)
{
  DoDisconnect(p, userId);
  p.DestroyActor(actorId);
}
}

TEST_CASE("The server keeps the lock the plugin places", "[Lock][espm]")
{
  auto& p = GetPartOne();

  auto& chest = p.worldState.GetFormAt<MpObjectReference>(kBanditChest);
  CHECK(chest.HasLock());
  CHECK(chest.IsLocked());
  CHECK(chest.GetLockLevel() == 50);
  CHECK(chest.GetLockKey() == 0);

  auto& korir = p.worldState.GetFormAt<MpObjectReference>(kKorirChest);
  CHECK(korir.GetLockLevel() == 75);
  CHECK(korir.GetLockKey() == kKorirKey);

  auto& open = p.worldState.GetFormAt<MpObjectReference>(kBreezehomeChest);
  CHECK_FALSE(open.HasLock());
  CHECK_FALSE(open.IsLocked());
  // Unlocking what has no lock puts nothing on it.
  open.SetLocked(false);
  CHECK_FALSE(open.HasLock());
  CHECK_FALSE(open.GetChangeForm().isLocked.has_value());
}

TEST_CASE("Lockpicks require the skill but a carried key still works", "[Lock][espm]")
{
  auto& p = GetPartOne();
  auto& chest = p.worldState.GetFormAt<MpObjectReference>(kKorirChest);
  auto& actor = PersonAt(p, 0, 0xff000000, chest, kKorirHouse, 60);
  chest.SetLocked(true);
  actor.AddItem(kLockpick, 2);
  actor.SetPropertyValueDump("thornswoodCharacter", R"({"unlocks":{}})", false, false);
  REQUIRE_FALSE(chest.OpenLock(actor));
  REQUIRE(chest.IsLocked());
  REQUIRE(chest.BreakLockpicks(actor, 1) == 0);
  REQUIRE(actor.GetInventory().GetItemCount(kLockpick) == 2);
  auto notices = [&] {
    p.Tick();
    size_t count = 0;
    for (const auto& m : p.Messages()) {
      if (m.userId == 0 && m.j["t"] == MsgType::SpSnippet &&
          m.j["class"] == "Debug" && m.j["function"] == "Notification" &&
          m.j["arguments"][0] == "Lockpicking skill required.") {
        ++count;
      }
    }
    return count;
  };
  p.Messages().clear();
  Press(p, 0, kKorirChest);
  CHECK(notices() == 1);
  REQUIRE(chest.IsLocked());
  actor.SetPropertyValueDump("thornswoodCharacter", R"({"unlocks":{"locks":2}})", false, false);
  REQUIRE(chest.BreakLockpicks(actor, 1) == 1);
  REQUIRE(chest.OpenLock(actor));
  chest.SetLocked(true);
  actor.SetPropertyValueDump("thornswoodCharacter", R"({"unlocks":{}})", false, false);
  actor.AddItem(kKorirKey,1);
  p.Messages().clear();
  Press(p, 0, kKorirChest);
  CHECK(notices() == 0);
  REQUIRE_FALSE(chest.IsLocked());
  chest.SetLocked(true);
  REQUIRE(chest.OpenLock(actor));
  Leave(p,0,0xff000000);
}

// Thornswood #9463. A lockpick that broke in a person's game used to stay
// in the server's copy of the pack, and the next inventory handed it back.
TEST_CASE("A lockpick that broke in a person's game leaves the server's pack",
          "[Lock][espm]")
{
  auto& p = GetPartOne();
  auto& chest = p.worldState.GetFormAt<MpObjectReference>(kBanditChest);
  auto& actor = PersonAt(p, 0, 0xff000000, chest, kFortNeugrad, 60);
  actor.AddItem(kLockpick, 3);

  auto breakPicks = [&](uint32_t refrId, uint32_t count) {
    DoMessage(p, 0,
              nlohmann::json{ { "t", MsgType::BreakLockpick },
                              { "refrId", refrId },
                              { "count", count } });
  };

  breakPicks(kBanditChest, 1);
  CHECK(actor.GetInventory().GetItemCount(kLockpick) == 2);
  breakPicks(kBanditChest, 0);
  CHECK(actor.GetInventory().GetItemCount(kLockpick) == 2);

  // Never more than they carry.
  breakPicks(kBanditChest, 5);
  CHECK(actor.GetInventory().GetItemCount(kLockpick) == 0);
  breakPicks(kBanditChest, 1);
  CHECK(actor.GetInventory().GetItemCount(kLockpick) == 0);

  // Only at the lock: a reference in another cell, or one too far off,
  // takes nothing.
  actor.AddItem(kLockpick, 2);
  CHECK(chest.BreakLockpicks(actor, 1) == 1);
  auto& korir = p.worldState.GetFormAt<MpObjectReference>(kKorirChest);
  CHECK(korir.BreakLockpicks(actor, 1) == 0);
  actor.SetPos(chest.GetPos() + NiPoint3{ 2000, 0, 0 });
  CHECK(chest.BreakLockpicks(actor, 1) == 0);
  CHECK(actor.GetInventory().GetItemCount(kLockpick) == 1);

  Leave(p, 0, 0xff000000);
}

TEST_CASE("A game coming near a locked door is told it is locked",
          "[Lock][espm]")
{
  auto& p = GetPartOne();
  p.Messages().clear();
  auto& door = p.worldState.GetFormAt<MpObjectReference>(kJailDoor);
  PersonAt(p, 0, 0xff000000, door, kDragonsreachBasement, 60);

  auto res = FindRefrMessage<CreateActorMessage>(p, kJailDoor);
  REQUIRE(res.filteredMessages.size() == 1);
  REQUIRE(res.filteredMessages[0].props.isLocked.has_value());
  CHECK(*res.filteredMessages[0].props.isLocked == true);

  Leave(p, 0, 0xff000000);
}

TEST_CASE("A placed door keeps nearby views in step after a disabled arrival",
          "[Lock][espm]")
{
  auto& p = GetPartOne();
  auto& door = p.worldState.GetFormAt<MpObjectReference>(kJailDoor);
  door.Disable();
  p.Messages().clear();
  PersonAt(p, 0, 0xff000000, door, kDragonsreachBasement, 60);
  const auto initial = FindRefrMessage<CreateActorMessage>(p, kJailDoor);
  REQUIRE(initial.filteredMessages.size() == 1);
  CHECK(initial.filteredMessages[0].props.isDisabled.value_or(false));

  PersonAt(p, 1, 0xff000001, door, kDragonsreachBasement, -60);
  door.ForceSubscriptionsUpdate();
  auto& chest = p.worldState.GetFormAt<MpObjectReference>(kKorirChest);
  auto& away = PersonAt(p, 2, 0xff000002, chest, kKorirHouse, 60);
  const auto& listeners = chest.GetActorListeners();
  REQUIRE(std::find(listeners.begin(), listeners.end(), &away) !=
          listeners.end());
  p.Messages().clear();

  // The Papyrus snippet alone switches the game reference but leaves the
  // door's view with the old flag. A repeated switch is not another change.
  PapyrusObjectReference papyrus;
  papyrus.Enable(door.ToVarValue(), { VarValue(false) });
  door.Enable();
  papyrus.Disable(door.ToVarValue(), { VarValue(false) });
  door.Disable();
  chest.Disable();
  chest.Enable();

  std::vector<std::string> updates[2];
  for (const auto& m : p.Messages()) {
    if (m.j.value("t", -1) != static_cast<int>(MsgType::UpdateProperty) ||
        m.j.value("propName", "") != "isDisabled") {
      continue;
    }
    REQUIRE((m.userId == 0 || m.userId == 1));
    CHECK(m.reliable);
    CHECK(m.j.at("refrId") == kJailDoor);
    CHECK(m.j.at("idx") == door.GetIdx());
    CHECK(m.j.at("baseRecordType") == "DOOR");
    updates[m.userId].push_back(m.j.at("dataDump").get<std::string>());
  }
  for (const auto& seen : updates) {
    CHECK(seen == std::vector<std::string>{ "false", "true" });
  }
  Leave(p, 2, 0xff000002);
  Leave(p, 1, 0xff000001);
  Leave(p, 0, 0xff000000);
}

// The gamemode events a press raised, by name, in order.
class EventNamesListener : public FakeListener
{
public:
  bool OnMpApiEvent(const GameModeEvent& event) override
  {
    names.push_back(event.GetName());
    return true;
  }

  std::vector<std::string> names;
};

TEST_CASE("A press on a shut lock is refused and the presser told",
          "[Lock][espm]")
{
  auto& p = GetPartOne();
  auto listener = std::make_shared<EventNamesListener>();
  p.AddListener(listener);
  auto& chest = p.worldState.GetFormAt<MpObjectReference>(kBanditChest);
  PersonAt(p, 0, 0xff000000, chest, kFortNeugrad, 60);
  p.Messages().clear();
  listener->names.clear();

  Press(p, 0, kBanditChest);
  CHECK_FALSE(chest.IsOpen());
  CHECK(chest.IsLocked());
  CHECK(LockNews(p, 0, kBanditChest) == std::vector<std::string>{ "true" });
  // Refused before anything hears of it: the gamemode is not asked about a
  // press that opens nothing.
  CHECK(std::find(listener->names.begin(), listener->names.end(),
                  "onActivate") == listener->names.end());

  Leave(p, 0, 0xff000000);
  auto& ls = p.worldState.listeners;
  ls.erase(std::remove(ls.begin(), ls.end(), listener), ls.end());
}

TEST_CASE("A lock picked by one person is open for everybody", "[Lock][espm]")
{
  auto& p = GetPartOne();
  auto& chest = p.worldState.GetFormAt<MpObjectReference>(kBanditChest);
  auto& picker = PersonAt(p, 0, 0xff000000, chest, kFortNeugrad, 60);
  PersonAt(p, 1, 0xff000001, chest, kFortNeugrad, -60);
  chest.ForceSubscriptionsUpdate();

  SECTION("told by its own message")
  {
    picker.AddItem(kLockpick, 1);
    p.Messages().clear();
    OpenLock(p, 0, kBanditChest);
    CHECK_FALSE(chest.IsLocked());
    CHECK(LockNews(p, 0, kBanditChest) == std::vector<std::string>{ "false" });
    CHECK(LockNews(p, 1, kBanditChest) == std::vector<std::string>{ "false" });

    // Now anybody's press opens it.
    Press(p, 1, kBanditChest);
    CHECK(chest.IsOpen());
  }

  SECTION("told with the press, which may arrive first")
  {
    picker.AddItem(kLockpick, 1);
    p.Messages().clear();
    Press(p, 0, kBanditChest, true);
    CHECK_FALSE(chest.IsLocked());
    CHECK(chest.IsOpen());
    CHECK(LockNews(p, 1, kBanditChest) == std::vector<std::string>{ "false" });
  }

  SECTION("not by somebody who carries no lockpick")
  {
    p.Messages().clear();
    OpenLock(p, 0, kBanditChest);
    Press(p, 0, kBanditChest, true);
    CHECK(chest.IsLocked());
    CHECK_FALSE(chest.IsOpen());
    // Once for the OpenLock and once for the press.
    CHECK(LockNews(p, 0, kBanditChest) ==
          std::vector<std::string>{ "true", "true" });
    CHECK(LockNews(p, 1, kBanditChest).empty());
  }

  SECTION("not by somebody who is not at it")
  {
    picker.AddItem(kLockpick, 1);
    picker.SetPos(chest.GetPos() + NiPoint3{ 2000, 0, 0 });
    p.Messages().clear();
    OpenLock(p, 0, kBanditChest);
    CHECK(chest.IsLocked());
  }

  Leave(p, 0, 0xff000000);
  Leave(p, 1, 0xff000001);
}

TEST_CASE("A lock that needs its key opens only with it", "[Lock][espm]")
{
  auto& p = GetPartOne();
  auto& chest = p.worldState.GetFormAt<MpObjectReference>(kIngunChest);
  auto& person = PersonAt(p, 0, 0xff000000, chest, kElgrims, 60);
  person.AddItem(kLockpick, 5);

  OpenLock(p, 0, kIngunChest);
  CHECK(chest.IsLocked());

  // The key opens it on a press, as the game's own does.
  person.AddItem(kIngunKey, 1);
  Press(p, 0, kIngunChest);
  CHECK_FALSE(chest.IsLocked());
  CHECK(chest.IsOpen());

  Leave(p, 0, 0xff000000);
}

TEST_CASE("A key opens a lock that a pick could too", "[Lock][espm]")
{
  auto& p = GetPartOne();
  auto& chest = p.worldState.GetFormAt<MpObjectReference>(kKorirChest);
  auto& person = PersonAt(p, 0, 0xff000000, chest, kKorirHouse, 60);
  person.AddItem(kKorirKey, 1);

  OpenLock(p, 0, kKorirChest);
  CHECK_FALSE(chest.IsLocked());

  Leave(p, 0, 0xff000000);
}

class LockOpenedListener : public FakeListener
{
public:
  bool OnMpApiEvent(const GameModeEvent& event) override
  {
    if (std::string(event.GetName()) == "onLockOpened") {
      opened.push_back(event.GetArgumentsJsonArray());
    }
    return true;
  }

  std::vector<std::string> opened;
};

std::string Opened(uint32_t refrId, uint32_t actorId, const char* how)
{
  return "[" + std::to_string(refrId) + "," + std::to_string(actorId) +
    ",\"" + how + "\"]";
}

TEST_CASE("The gamemode hears who opened a lock, and how", "[Lock][espm]")
{
  auto& p = GetPartOne();
  auto listener = std::make_shared<LockOpenedListener>();
  p.AddListener(listener);

  SECTION("a pick")
  {
    auto& chest = p.worldState.GetFormAt<MpObjectReference>(kBanditChest);
    chest.SetLocked(true);
    auto& person = PersonAt(p, 0, 0xff000000, chest, kFortNeugrad, 60);
    OpenLock(p, 0, kBanditChest);
    CHECK(listener->opened.empty()); // no lockpick: refused, nothing said
    person.AddItem(kLockpick, 1);
    OpenLock(p, 0, kBanditChest);
    CHECK(listener->opened ==
          std::vector<std::string>{ Opened(kBanditChest, 0xff000000,
                                           "lockpick") });
  }

  SECTION("a key at a press")
  {
    auto& chest = p.worldState.GetFormAt<MpObjectReference>(kIngunChest);
    chest.SetLocked(true);
    auto& person = PersonAt(p, 0, 0xff000000, chest, kElgrims, 60);
    person.AddItem(kIngunKey, 1);
    Press(p, 0, kIngunChest);
    CHECK(listener->opened ==
          std::vector<std::string>{ Opened(kIngunChest, 0xff000000, "key") });
  }

  Leave(p, 0, 0xff000000);
  auto& ls = p.worldState.listeners;
  ls.erase(std::remove(ls.begin(), ls.end(), listener), ls.end());
}

// Thornswood #9672. Odin's Ondusi's Opening and Unhinging give their caster
// a perk for a few seconds whose Activate entry opens a lock of Apprentice or
// Adept level or lower. The server keeps the perks a checked cast gives
// (MpActor::GiveSpellPerk) and OpenLock asks their Activate entries; Odin is
// not in the test data, so these hold what Skyrim.esm can: a perk is kept
// only while its spell lasts, and one with no Activate entry opens nothing.
TEST_CASE("A spell's perk is kept while it lasts and opens only what its "
          "Activate entry opens",
          "[Lock][espm]")
{
  auto& p = GetPartOne();
  auto& chest = p.worldState.GetFormAt<MpObjectReference>(kBanditChest);
  chest.SetLocked(true);
  auto& person = PersonAt(p, 0, 0xff000000, chest, kFortNeugrad, 60);
  person.SetPropertyValueDump("thornswoodCharacter",
                              R"({"unlocks":{"locks":2}})", false, false);

  const auto now = p.worldState.GetTimerNow();
  constexpr uint32_t kAlchemySkillBoosts = 0xa725c; // no Activate entry
  person.GiveSpellPerk(kAlchemySkillBoosts, now + std::chrono::seconds(5));
  CHECK(person.GetSpellPerks(now) ==
        std::vector<uint32_t>{ kAlchemySkillBoosts });
  CHECK(person.GetSpellPerks(now + std::chrono::seconds(6)).empty());
  // A second cast starts its time again, and the perk is held once.
  person.GiveSpellPerk(kAlchemySkillBoosts, now + std::chrono::seconds(10));
  CHECK(person.GetSpellPerks(now + std::chrono::seconds(6)) ==
        std::vector<uint32_t>{ kAlchemySkillBoosts });

  // No lockpick, and the perk the spell gave has no Activate entry.
  CHECK_FALSE(chest.OpenLock(person));
  CHECK(chest.IsLocked());

  Leave(p, 0, 0xff000000);
}

TEST_CASE("An opened lock stays open across a restart, and locking again "
          "works",
          "[Lock][espm]")
{
  MpChangeForm saved;
  {
    WorldState world;
    world.AttachEspm(&GetEspmLoader(),
                     [] { return FormCallbacks::DoNothing(); });
    auto& chest = world.GetFormAt<MpObjectReference>(kBanditChest);
    chest.SetLocked(false);
    saved = ThroughJson(chest.GetChangeForm());
  }
  REQUIRE(saved.isLocked == std::optional<bool>(false));

  WorldState restarted;
  restarted.AttachEspm(&GetEspmLoader(),
                       [] { return FormCallbacks::DoNothing(); });
  restarted.LoadChangeForm(saved, FormCallbacks::DoNothing());
  auto& chest = restarted.GetFormAt<MpObjectReference>(kBanditChest);
  CHECK(chest.HasLock());
  CHECK_FALSE(chest.IsLocked());

  chest.SetLocked(true);
  CHECK(chest.IsLocked());
  CHECK(ThroughJson(chest.GetChangeForm()).isLocked ==
        std::optional<bool>(true));
}

TEST_CASE("Both halves of a load door share the lock on one of them",
          "[Lock][espm]")
{
  MpChangeForm saved;
  {
    WorldState world;
    world.AttachEspm(&GetEspmLoader(),
                     [] { return FormCallbacks::DoNothing(); });
    auto& basement = world.GetFormAt<MpObjectReference>(kNiranyeBasementDoor);
    // The basement's half has no lock of its own: it answers with the
    // house's.
    CHECK(basement.HasLock());
    CHECK(basement.IsLocked());
    CHECK(basement.GetLockLevel() == 50);

    // Opening it from either side opens the pair, kept on the house's half.
    basement.SetLocked(false);
    auto& house = world.GetFormAt<MpObjectReference>(kNiranyeHouseDoor);
    CHECK_FALSE(house.IsLocked());
    CHECK_FALSE(basement.IsLocked());
    CHECK_FALSE(basement.GetChangeForm().isLocked.has_value());
    saved = ThroughJson(house.GetChangeForm());
  }
  REQUIRE(saved.isLocked == std::optional<bool>(false));

  // After a restart the house's saved change form waits until its half is
  // made, and the basement's half reads it from there.
  WorldState restarted;
  restarted.AttachEspm(&GetEspmLoader(),
                       [] { return FormCallbacks::DoNothing(); });
  restarted.LoadChangeForm(saved, FormCallbacks::DoNothing());
  auto& basement =
    restarted.GetFormAt<MpObjectReference>(kNiranyeBasementDoor);
  CHECK_FALSE(basement.IsLocked());
}

TEST_CASE("The half a plugin did not lock lets people through",
          "[Lock][espm]")
{
  // Thornswood #9550: a barred door, or a locked house, from inside. The
  // plugin puts the lock on the house's half only. The basement's half
  // answers with it (the game keeps one lock for both halves), and is
  // latched by the plugin: the stair goes up and the house stays locked.
  auto& p = GetPartOne();
  auto& basement =
    p.worldState.GetFormAt<MpObjectReference>(kNiranyeBasementDoor);
  auto& house = p.worldState.GetFormAt<MpObjectReference>(kNiranyeHouseDoor);
  REQUIRE(house.IsLocked());
  REQUIRE_FALSE(house.GetChangeForm().isLocked.has_value());
  CHECK(basement.IsLocked());
  CHECK(basement.HasLockLatch());
  CHECK_FALSE(basement.GetChangeForm().lockLatch);
  // The locked half is not latched: the street side stays shut.
  CHECK_FALSE(house.HasLockLatch());

  const FormDesc cellDesc = basement.GetCellOrWorld();
  const uint32_t cell = cellDesc.ToFormId(p.worldState.espmFiles);
  auto& person = PersonAt(p, 0, 0xff000000, basement, cell, 60);
  p.Messages().clear();
  Press(p, 0, kNiranyeBasementDoor);
  CHECK_FALSE(person.GetCellOrWorld() == cellDesc);
  CHECK(house.IsLocked());
  CHECK_FALSE(house.GetChangeForm().isLocked.has_value());
  Leave(p, 0, 0xff000000);

  // Once the server turns the lock it is the pair's: the plugin's latch
  // ends, and games near the basement's half are told.
  {
    WorldState world;
    world.AttachEspm(&GetEspmLoader(),
                     [] { return FormCallbacks::DoNothing(); });
    auto& b = world.GetFormAt<MpObjectReference>(kNiranyeBasementDoor);
    auto& h = world.GetFormAt<MpObjectReference>(kNiranyeHouseDoor);
    REQUIRE(b.HasLockLatch());
    h.SetLocked(true);
    CHECK(h.GetChangeForm().isLocked == std::optional<bool>(true));
    CHECK_FALSE(b.HasLockLatch());
    CHECK(b.IsLocked());
    // A latch the gamemode puts on it still holds.
    b.SetLockLatch(true);
    CHECK(b.HasLockLatch());
  }
}

TEST_CASE("A latched way out lets people out and leaves the lock shut",
          "[Lock][espm]")
{
  auto& p = GetPartOne();
  auto& basement =
    p.worldState.GetFormAt<MpObjectReference>(kNiranyeBasementDoor);
  auto& house = p.worldState.GetFormAt<MpObjectReference>(kNiranyeHouseDoor);
  basement.SetLocked(true);
  REQUIRE(house.IsLocked());
  const FormDesc cellDesc = basement.GetCellOrWorld();
  const uint32_t cell = cellDesc.ToFormId(p.worldState.espmFiles);
  auto& person = PersonAt(p, 0, 0xff000000, basement, cell, 60);

  SECTION("with no latch the press is refused")
  {
    p.Messages().clear();
    Press(p, 0, kNiranyeBasementDoor);
    CHECK(LockNews(p, 0, kNiranyeBasementDoor) ==
          std::vector<std::string>{ "true" });
    CHECK(person.GetCellOrWorld() == cellDesc);
  }

  SECTION("with a latch the press goes through, and it stays locked")
  {
    p.Messages().clear();
    basement.SetLockLatch(true);
    CHECK(basement.HasLockLatch());
    // Games near it are told, so they send the press.
    bool told = false;
    for (auto& m : p.Messages()) {
      told = told ||
        (m.j.value("t", -1) == static_cast<int>(MsgType::UpdateProperty) &&
         m.j.value("propName", "") == "lockLatch" &&
         m.j.value("refrId", 0u) == kNiranyeBasementDoor &&
         m.j.value("dataDump", "") == "true");
    }
    CHECK(told);

    p.Messages().clear();
    Press(p, 0, kNiranyeBasementDoor);
    CHECK_FALSE(person.GetCellOrWorld() == cellDesc);
    CHECK(basement.IsLocked());
    CHECK(house.IsLocked());
    CHECK_FALSE(basement.IsOpen());
    CHECK(LockNews(p, 0, kNiranyeBasementDoor).empty());
    // The latch is this half's, saved with it; the outside half has none.
    CHECK_FALSE(house.HasLockLatch());
    CHECK(ThroughJson(basement.GetChangeForm()).lockLatch);
    basement.SetLockLatch(false);
    CHECK_FALSE(basement.HasLockLatch());
  }

  Leave(p, 0, 0xff000000);
}

// Thornswood #10362. A guard locked a cell whose door stood open. The server
// kept the door as open and locked: each game shut it with the lock, was told
// it was open, and swung it again for as long as anybody was near it.
TEST_CASE("Locking an open door shuts it, before any game hears of the lock",
          "[Lock][espm]")
{
  auto& p = GetPartOne();
  auto& door = p.worldState.GetFormAt<MpObjectReference>(kJailDoor);
  door.SetLocked(false);
  PersonAt(p, 0, 0xff000000, door, kDragonsreachBasement, 60);
  Press(p, 0, kJailDoor);
  REQUIRE(door.IsOpen());

  p.Messages().clear();
  door.SetLocked(true);
  CHECK(door.IsLocked());
  CHECK_FALSE(door.IsOpen());
  std::vector<std::string> told;
  for (auto& m : p.Messages()) {
    if (m.userId == 0 && m.j.value("refrId", 0u) == kJailDoor &&
        m.j.value("t", -1) == static_cast<int>(MsgType::UpdateProperty)) {
      told.push_back(m.j.at("propName").get<std::string>() + " " +
                     m.j.at("dataDump").get<std::string>());
    }
  }
  CHECK(told == std::vector<std::string>{ "isOpen false", "isLocked true" });

  // Unlocking it does not open it.
  door.SetLocked(false);
  CHECK_FALSE(door.IsOpen());

  Leave(p, 0, 0xff000000);
  door.SetLocked(true);
}

// Thornswood #4302. A door the server stands in a room has a DOOR base
// but no plugin REFR. It swings in place and shares the ordinary lock.
TEST_CASE("A server-placed door swings without a load destination",
          "[Lock][espm]")
{
  constexpr uint32_t kDoor = 0xff000902;
  constexpr uint32_t kPerson = 0xff000900;
  constexpr uint32_t kFarmhouseDoor = 0xc78a3;
  auto& p = GetPartOne();
  p.worldState.AddForm(
    std::make_unique<MpObjectReference>(
      LocationalData{ { 0, 0, 0 }, {}, FormDesc::Tamriel() },
      p.CreateFormCallbacks(), kFarmhouseDoor, "DOOR"),
    kDoor);
  auto& door = p.worldState.GetFormAt<MpObjectReference>(kDoor);
  auto& person = PersonAt(p, 0, kPerson, door, 0x3c, 60);
  REQUIRE_FALSE(door.IsEspmForm());
  REQUIRE_FALSE(door.IsOpen());

  Press(p, 0, kDoor);
  CHECK(door.IsOpen());
  CHECK(person.GetCellOrWorld() == FormDesc::Tamriel());
  Press(p, 0, kDoor);
  CHECK_FALSE(door.IsOpen());
  door.SetLocked(true);
  Press(p, 0, kDoor);
  CHECK_FALSE(door.IsOpen());
  door.SetLocked(false);
  Press(p, 0, kDoor);
  CHECK(door.IsOpen());
  Leave(p, 0, kPerson);
}

// Thornswood #10717. An NPC's press left a locked cell open and locked.
TEST_CASE("An NPC's press opens no locked door or container", "[Lock][espm]")
{
  auto& p = GetPartOne();
  for (const uint32_t refrId : { kJailDoor, kBanditChest }) {
    auto& refr = p.worldState.GetFormAt<MpObjectReference>(refrId);
    const uint32_t cell =
      refr.GetCellOrWorld().ToFormId(p.worldState.espmFiles);
    refr.SetLocked(true);
    REQUIRE_FALSE(refr.IsOpen());
    p.CreateActor(0xff000001, refr.GetPos() + NiPoint3{ 60, 0, 0 }, 0, cell);

    refr.Activate(p.worldState.GetFormAt<MpActor>(0xff000001));
    CHECK(refr.IsLocked());
    CHECK_FALSE(refr.IsOpen());
    p.DestroyActor(0xff000001);
  }

  // Unlocked, the cell opens for one as before.
  auto& door = p.worldState.GetFormAt<MpObjectReference>(kJailDoor);
  door.SetLocked(false);
  p.CreateActor(0xff000001, door.GetPos() + NiPoint3{ 60, 0, 0 }, 0,
                kDragonsreachBasement);
  door.Activate(p.worldState.GetFormAt<MpActor>(0xff000001));
  CHECK(door.IsOpen());
  p.DestroyActor(0xff000001);
  door.SetLocked(true);
}

TEST_CASE("An NPC goes through a locked load door, which stays shut",
          "[Lock][espm]")
{
  auto& p = GetPartOne();
  auto& door = p.worldState.GetFormAt<MpObjectReference>(kNiranyeBasementDoor);
  door.SetLocked(true);
  const FormDesc cellDesc = door.GetCellOrWorld();
  p.CreateActor(0xff000001, door.GetPos() + NiPoint3{ 60, 0, 0 }, 0,
                cellDesc.ToFormId(p.worldState.espmFiles));
  auto& npc = p.worldState.GetFormAt<MpActor>(0xff000001);

  door.Activate(npc);
  CHECK_FALSE(npc.GetCellOrWorld() == cellDesc);
  CHECK(door.IsLocked());
  CHECK_FALSE(door.IsOpen());
  p.DestroyActor(0xff000001);
}

TEST_CASE("Locking one half of a load door shuts both", "[Lock][espm]")
{
  WorldState world;
  world.AttachEspm(&GetEspmLoader(),
                   [] { return FormCallbacks::DoNothing(); });
  auto& house = world.GetFormAt<MpObjectReference>(kNiranyeHouseDoor);
  auto& basement = world.GetFormAt<MpObjectReference>(kNiranyeBasementDoor);
  house.SetLocked(false);
  house.SetOpen(true);
  basement.SetOpen(true);

  basement.SetLocked(true);
  CHECK(house.IsLocked());
  CHECK_FALSE(house.IsOpen());
  CHECK_FALSE(basement.IsOpen());
}

TEST_CASE("A door that does not teleport takes no latch", "[Lock][espm]")
{
  auto& p = GetPartOne();
  auto& door = p.worldState.GetFormAt<MpObjectReference>(kJailDoor);
  door.SetLockLatch(true);
  CHECK_FALSE(door.HasLockLatch());
  CHECK_FALSE(door.GetChangeForm().lockLatch);
  // Nor does a container.
  auto& chest = p.worldState.GetFormAt<MpObjectReference>(kBanditChest);
  chest.SetLockLatch(true);
  CHECK_FALSE(chest.GetChangeForm().lockLatch);
}

// Thornswood #9672. A level a script on the server set (Odin's Latch Crack
// lowers the locks around its caster) is kept and told to every game: to one
// near the lock when it changes, and to one that comes near it later.
TEST_CASE("A lock's level a script set is told to every game near it",
          "[Lock][espm]")
{
  auto& p = GetPartOne();
  p.Messages().clear();
  auto& chest = p.worldState.GetFormAt<MpObjectReference>(kKorirChest);
  REQUIRE(chest.GetLockLevel() == 75);
  PersonAt(p, 0, 0xff000000, chest, kKorirHouse, 60);
  // A chest as the plugins place it is not sent at all (PartOne,
  // IsAsThePluginsPlaceIt), and one an earlier case changed is sent without
  // a level: the plugin's level is the one the game loaded it with.
  auto first = FindRefrMessage<CreateActorMessage>(p, kKorirChest);
  for (auto& m : first.filteredMessages) {
    CHECK_FALSE(m.props.lockLevel.has_value());
  }

  p.Messages().clear();
  chest.SetLockLevel(50);
  CHECK(chest.GetLockLevel() == 50);
  std::vector<std::string> told;
  for (auto& m : p.Messages()) {
    if (m.userId == 0 &&
        m.j.value("t", -1) == static_cast<int>(MsgType::UpdateProperty) &&
        m.j.value("propName", "") == "lockLevel" &&
        m.j.value("refrId", 0u) == kKorirChest) {
      told.push_back(m.j.at("dataDump").get<std::string>());
    }
  }
  REQUIRE(told == std::vector<std::string>{ "50" });

  p.Messages().clear();
  PersonAt(p, 1, 0xff000001, chest, kKorirHouse, -60);
  auto later = FindRefrMessage<CreateActorMessage>(p, kKorirChest);
  REQUIRE(!later.filteredMessages.empty());
  REQUIRE(later.filteredMessages.back().props.lockLevel.has_value());
  CHECK(*later.filteredMessages.back().props.lockLevel == 50);
  // Kept with the lock across a restart.
  CHECK(ThroughJson(chest.GetChangeForm()).lockLevel ==
        std::optional<int32_t>(50));

  Leave(p, 1, 0xff000001);
  Leave(p, 0, 0xff000000);
  chest.SetLockLevel(75);
}

TEST_CASE("The Papyrus lock natives work on the server's lock", "[Lock][espm]")
{
  auto& p = GetPartOne();
  auto& chest = p.worldState.GetFormAt<MpObjectReference>(kBanditChest);
  PapyrusObjectReference papyrus;

  CHECK(static_cast<bool>(papyrus.IsLocked(chest.ToVarValue(), {})));
  CHECK(static_cast<int>(papyrus.GetLockLevel(chest.ToVarValue(), {})) == 50);

  papyrus.Lock(chest.ToVarValue(), { VarValue(false), VarValue(false) });
  CHECK_FALSE(chest.IsLocked());
  CHECK_FALSE(static_cast<bool>(papyrus.IsLocked(chest.ToVarValue(), {})));

  papyrus.SetLockLevel(chest.ToVarValue(), { VarValue(75) });
  papyrus.Lock(chest.ToVarValue(), {});
  CHECK(chest.IsLocked());
  CHECK(chest.GetLockLevel() == 75);

  // A reference with no lock gets one when a script locks it.
  auto& open = p.worldState.GetFormAt<MpObjectReference>(kBreezehomeChest);
  papyrus.Lock(open.ToVarValue(), { VarValue(true) });
  CHECK(open.HasLock());
  CHECK(open.IsLocked());
}
}
