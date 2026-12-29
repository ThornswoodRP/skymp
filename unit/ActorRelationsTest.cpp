// THORNSWOOD (Thornswood #8190). Actor.GetFactionReaction and
// Actor.GetRelationshipRank, which the game's scripts ask and the server never
// answered. The first two tests build small plugins of their own, so they need
// no game data.
#include "FormCallbacks.h"
#include "MpActor.h"
#include "PartOne.h"
#include "TestUtils.hpp"
#include "WorldState.h"
#include "libespm/Loader.h"
#include "libespm/espm.h"
#include "script_objects/MpFormGameObject.h"
#include "script_storages/DirectoryScriptStorage.h"
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

extern espm::Loader& GetEspmLoader();

// Everything is inside the namespace: files here are compiled in batches, and
// others have helpers of the same names.
namespace actor_relations_test {

std::string Bytes(uint32_t value, size_t size)
{
  return std::string(reinterpret_cast<const char*>(&value), size);
}

std::string Field(const char* type, const std::string& data)
{
  return std::string(type, 4) +
    Bytes(static_cast<uint32_t>(data.size()), 2) + data;
}

std::string Record(const char* type, uint32_t id, const std::string& fields,
                   uint32_t flags = 0)
{
  return std::string(type, 4) +
    Bytes(static_cast<uint32_t>(fields.size()), 4) + Bytes(flags, 4) +
    Bytes(id, 4) + Bytes(0, 4) + Bytes(44, 4) + fields;
}

std::string Group(const char* label, const std::string& records)
{
  return "GRUP" + Bytes(static_cast<uint32_t>(24 + records.size()), 4) +
    std::string(label, 4) + std::string(12, '\0') + records;
}

std::string Header(const std::vector<std::string>& masters)
{
  const float version = 1.7f;
  std::string hedr(reinterpret_cast<const char*>(&version), 4);
  hedr += Bytes(0, 4) + Bytes(0x800, 4);
  std::string fields = Field("HEDR", hedr);
  for (const auto& master : masters) {
    fields += Field("MAST", master + std::string(1, '\0')) +
      Field("DATA", std::string(8, '\0'));
  }
  return Record("TES4", 0, fields);
}

using Pairs = std::vector<std::pair<uint32_t, int32_t>>;

std::string Faction(uint32_t id, const Pairs& reactions)
{
  std::string fields;
  for (const auto& [target, reaction] : reactions) {
    fields += Field("XNAM",
                    Bytes(target, 4) + Bytes(0, 4) +
                      Bytes(static_cast<uint32_t>(reaction), 4));
  }
  return Record("FACT", id, fields + Field("DATA", Bytes(0, 4)));
}

std::string Npc(uint32_t id, const Pairs& factions = {})
{
  std::string fields = Field("ACBS", std::string(24, '\0'));
  for (const auto& [faction, rank] : factions) {
    fields += Field("SNAM",
                    Bytes(faction, 4) +
                      Bytes(static_cast<uint32_t>(rank), 4));
  }
  return Record("NPC_", id, fields);
}

// level as the file has it: 0 Lover to 8 Archnemesis
std::string Relationship(uint32_t id, uint32_t parent, uint32_t child,
                         uint32_t level, uint32_t flags = 0)
{
  return Record("RELA", id,
                Field("DATA",
                      Bytes(parent, 4) + Bytes(child, 4) + Bytes(level, 2) +
                        std::string(2, '\0') + Bytes(0, 4)),
                flags);
}

struct World
{
  std::filesystem::path dir;
  std::unique_ptr<espm::Loader> loader;
  std::unique_ptr<PartOne> partOne = std::make_unique<PartOne>();
  uint32_t nextId = 0xff000100;

  World(const std::string& name,
        const std::vector<std::pair<std::string, std::string>>& plugins)
    : dir(std::filesystem::temp_directory_path() / name)
  {
    std::filesystem::create_directories(dir);
    std::vector<std::filesystem::path> files;
    for (const auto& [file, content] : plugins) {
      std::ofstream(dir / file, std::ios::binary) << content;
      files.push_back(file);
    }
    loader = std::make_unique<espm::Loader>(
      dir, files, nullptr, espm::Loader::BufferType::AllocatedBuffer);
    partOne->worldState.AttachScriptStorage(
      std::make_shared<DirectoryScriptStorage>(TEST_PEX_DIR));
    partOne->AttachEspm(loader.get());
  }

  ~World()
  {
    partOne.reset();
    loader.reset();
    std::filesystem::remove_all(dir);
  }

  MpActor& Add(uint32_t baseId)
  {
    const uint32_t id = nextId++;
    partOne->worldState.AddForm(
      std::make_unique<MpActor>(LocationalData{ {}, {}, FormDesc::Tamriel() },
                                FormCallbacks::DoNothing(), baseId),
      id);
    return partOne->worldState.GetFormAt<MpActor>(id);
  }

  int32_t Ask(const char* function, MpActor& self, MpActor& other)
  {
    std::vector<VarValue> args{ VarValue(other.ToGameObject()) };
    const auto object = self.ToGameObject();
    const auto result = partOne->worldState.GetPapyrusVm().CallMethod(
      object.get(), function, args);
    INFO(function);
    REQUIRE(result.GetType() == VarValue::kType_Integer);
    return static_cast<int32_t>(result);
  }
};

TEST_CASE("A script asks how one actor's factions take another's",
          "[Papyrus][ActorRelations]")
{
  constexpr uint32_t kBandits = 0x801, kGuards = 0x802, kHounds = 0x803,
                     kTown = 0x804;
  constexpr uint32_t kBandit = 0x811, kGuard = 0x812, kHound = 0x813,
                     kTraitor = 0x814, kFormer = 0x815, kTownsman = 0x816;
  World world(
    "tw-faction-reaction",
    { { "Base.esm",
        Header({}) +
          Group("FACT",
                Faction(kBandits, { { kBandits, 2 }, { kGuards, 1 } }) +
                  Faction(kGuards, { { kBandits, 1 }, { kTown, 3 } }) +
                  Faction(kHounds, {}) + Faction(kTown, {})) +
          Group("NPC_",
                Npc(kBandit, { { kBandits, 0 } }) +
                  Npc(kGuard, { { kGuards, 0 } }) +
                  Npc(kHound, { { kHounds, 0 } }) +
                  Npc(kTraitor, { { kTown, 0 }, { kBandits, 0 } }) +
                  Npc(kFormer, { { kBandits, -1 } }) +
                  Npc(kTownsman, { { kTown, 0 } })) } });
  auto& bandit = world.Add(kBandit);
  auto& otherBandit = world.Add(kBandit);
  auto& guard = world.Add(kGuard);
  auto& hound = world.Add(kHound);
  auto& otherHound = world.Add(kHound);
  auto& traitor = world.Add(kTraitor);
  auto& former = world.Add(kFormer);
  auto& townsman = world.Add(kTownsman);
  auto ask = [&](MpActor& self, MpActor& other) {
    return world.Ask("GetFactionReaction", self, other);
  };

  CHECK(ask(bandit, guard) == 1);
  CHECK(ask(bandit, otherBandit) == 2);
  CHECK(ask(guard, townsman) == 3);
  // Only the guards' record names the town.
  CHECK(ask(townsman, guard) == 0);
  // A shared faction says nothing by itself: the bandits' record names the
  // bandits, the hounds' does not name the hounds.
  CHECK(ask(hound, otherHound) == 0);
  CHECK(ask(hound, bandit) == 0);
  // Friend through the town and enemy through the bandits
  CHECK(ask(guard, traitor) == 3);
  // Rank -1 is no membership
  CHECK(ask(guard, former) == 0);

  // What a script changed since counts, not only the NPC's record.
  guard.RemoveFromFaction(
    FormDesc::FromFormId(kGuards, world.partOne->worldState.espmFiles));
  CHECK(ask(guard, bandit) == 0);
}

TEST_CASE("A script asks the relationship of two actors",
          "[Papyrus][ActorRelations]")
{
  constexpr uint32_t kSmith = 0x811, kWife = 0x812, kRival = 0x813,
                     kStranger = 0x814, kApprentice = 0x815;
  // In Late.esp's own file, and in the load order, its forms start with 01.
  constexpr uint32_t kNewcomer = 0x01000811;
  World world(
    "tw-relationship-rank",
    { { "Base.esm",
        Header({}) +
          Group("NPC_",
                Npc(kSmith) + Npc(kWife) + Npc(kRival) + Npc(kStranger) +
                  Npc(kApprentice)) +
          Group("RELA",
                Relationship(0x821, kSmith, kWife, 0) +
                  Relationship(0x822, kSmith, kRival, 3) +
                  Relationship(0x823, kSmith, kApprentice, 1)) },
      { "Late.esp",
        Header({ "Base.esm" }) + Group("NPC_", Npc(kNewcomer)) +
          Group("RELA",
                // The two fell out, and the apprentice left.
                Relationship(0x822, kSmith, kRival, 8) +
                  Relationship(0x823, kSmith, kApprentice, 1, 0x20) +
                  Relationship(0x01000821, kNewcomer, kSmith, 5)) } });
  auto& smith = world.Add(kSmith);
  auto ask = [&](MpActor& self, MpActor& other) {
    return world.Ask("GetRelationshipRank", self, other);
  };
  const std::vector<std::pair<uint32_t, int32_t>> expected = {
    { kWife, 4 },     { kRival, -4 },     { kNewcomer, -1 },
    { kStranger, 0 }, { kApprentice, 0 }, { kSmith, 0 },
  };
  for (const auto& [baseId, rank] : expected) {
    INFO(std::hex << baseId);
    auto& other = world.Add(baseId);
    CHECK(ask(smith, other) == rank);
    CHECK(ask(other, smith) == rank);
  }
}

TEST_CASE("The game's own relationship records are read", "[ActorRelations][espm]")
{
  const auto& browser = GetEspmLoader().GetBrowser();
  size_t read = 0;
  std::set<int32_t> ranks;
  for (const auto& lookup : browser.GetDistinctRecordsByType("RELA")) {
    const auto record = espm::Convert<espm::RELA>(lookup.rec);
    REQUIRE(record);
    const auto data = record->GetData(browser.GetCache());
    INFO(std::hex << lookup.ToGlobalId(lookup.rec->GetId()));
    CHECK(data.rank >= -4);
    CHECK(data.rank <= 4);
    ranks.insert(data.rank);
    for (const uint32_t id : { data.parentId, data.childId }) {
      if (id) {
        const auto npc = browser.LookupById(lookup.ToGlobalId(id));
        REQUIRE(npc.rec);
        CHECK(npc.rec->GetType() == "NPC_");
      }
    }
    ++read;
  }
  CHECK(read > 100);
  CHECK(ranks.size() > 3);
}

}
