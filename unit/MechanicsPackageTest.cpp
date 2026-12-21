// THORNSWOOD: the Server Mechanics package's natives (the package Patrick
// bought on 14 Dec 2026): its recipe gates (the package's own
// tests/CraftingGates.test.cpp, as checks here), the dungeon reward chest,
// the persistence fences and the recipe editor's snapshot.
#include "TestUtils.hpp"
#include <catch2/catch_all.hpp>

#include "MpObjectReference.h"
#include "ProfessionCraftingGates.h"
#include "WorldState.h"
#include "save_storages/AsyncSaveStorage.h"
#include <algorithm>
#include <nlohmann/json.hpp>

PartOne& GetPartOne();
extern espm::Loader& GetEspmLoader();

namespace MechanicsPackageTest {
namespace {

constexpr uint32_t kBanditChest = 0x5844f; // Fort Neugrad, no owner
constexpr uint32_t kIronDagger = 0x1397e;
constexpr uint32_t kGold = 0xf;
constexpr uint32_t kPerson = 0xff000e00;

// A storage whose saves are durable once acknowledged and that answers each
// batch on its own, as MongoDatabase does; the test says when a batch is
// saved or fails.
class FenceStorage
  : public Viet::ISaveStorage<MpChangeForm, FormDesc, std::vector<FormDesc>>
{
public:
  bool SupportsDurableUpsert() const noexcept override { return true; }
  bool SupportsUpsertOutcomes() const noexcept override { return true; }
  void UpsertWithOutcome(std::vector<std::optional<MpChangeForm>>&& forms,
                         const UpsertOutcomeCallback& cb) override
  {
    REQUIRE_FALSE(static_cast<bool>(outcome));
    pending = std::move(forms);
    outcome = cb;
  }
  void Upsert(std::vector<std::optional<MpChangeForm>>&&,
              const UpsertCallback&) override
  {
    FAIL("a fence's storage is asked for outcomes");
  }
  void IterateSync(const IterateSyncCallback&) override {}
  void Iterate(const IterateCallback& cb,
               const std::optional<std::vector<FormDesc>>&) override
  {
    cb({});
  }
  uint32_t GetNumFinishedUpserts() const override { return writes; }
  uint32_t GetNumFinishedIterates() const override { return 0; }
  bool GetRecycledChangeFormsBuffer(
    std::vector<std::optional<MpChangeForm>>&) override
  {
    return false;
  }
  const std::string& GetName() const override
  {
    static const std::string name = "fence-test";
    return name;
  }
  void Tick() override
  {
    if (!answer || !outcome) {
      return;
    }
    auto cb = std::move(outcome);
    outcome = {};
    const bool ok = *answer == Answer::Saved;
    answer.reset();
    if (ok) {
      ++writes;
      pending.clear();
      cb(nullptr);
      return;
    }
    cb(std::make_exception_ptr(
      Viet::AsyncSaveStorage<MpChangeForm, FormDesc, std::vector<FormDesc>>::
        UpsertFailedException(std::move(pending), "injected failure")));
  }
  bool Carries(uint32_t profileId) const
  {
    return std::any_of(pending.begin(), pending.end(), [&](const auto& f) {
      return f && f->profileId == static_cast<int32_t>(profileId);
    });
  }

  enum class Answer { Saved, Failed };
  std::optional<Answer> answer;
  std::vector<std::optional<MpChangeForm>> pending;
  UpsertOutcomeCallback outcome;
  uint32_t writes = 0;
};

nlohmann::json Reward(const char* operation, const char* grant = nullptr)
{
  nlohmann::json command = { { "operation", operation }, { "runId", "run-1" } };
  if (grant) {
    command["grantId"] = grant;
  }
  return command;
}
}
}

namespace M = MechanicsPackageTest;

TEST_CASE("A recipe gate opens on the profession perk it names",
          "[MechanicsPackage][CraftingGates]")
{
  using J = nlohmann::json;
  REQUIRE_FALSE(ProfessionCraftingGateValue("Unknown", J::object()));
  REQUIRE(ProfessionCraftingGateValue("RecipeGV_ExampleSmith", J::object())
            .value() == 0.f);
  J state = J::object();
  state["blacksmith"]["unlockedPerks"] = "invalid";
  REQUIRE(ProfessionCraftingGateValue("RecipeGV_ExampleSmith", state).value() ==
          0.f);
  state["blacksmith"]["unlockedPerks"] = J::array({ "example_smith" });
  REQUIRE(ProfessionCraftingGateValue("RecipeGV_ExampleSmith", state).value() ==
          1.f);
}

TEST_CASE("A dungeon reward chest is emptied, filled once and opened by its "
          "run",
          "[MechanicsPackage][DungeonReward][espm]")
{
  PartOne p;
  p.AttachEspm(&GetEspmLoader());
  REQUIRE(p.worldState.LookupFormById(M::kBanditChest));
  auto& chest = p.worldState.GetFormAt<MpObjectReference>(M::kBanditChest);
  REQUIRE_FALSE(chest.IsDungeonRewardContainer());

  chest.ConfigureDungeonReward(M::Reward("prepare").dump());
  REQUIRE(chest.IsDungeonRewardContainer());
  REQUIRE_FALSE(chest.IsDungeonRewardReady());
  REQUIRE(chest.GetInventory().IsEmpty());

  auto apply = M::Reward("apply", "grant-a");
  apply["entries"] = { { { "baseId", M::kIronDagger }, { "count", 2 } },
                       { { "baseId", M::kGold }, { "count", 150 } } };
  chest.ConfigureDungeonReward(apply.dump());
  REQUIRE(chest.GetInventory().GetItemCount(M::kIronDagger) == 2);
  REQUIRE(chest.GetInventory().GetItemCount(M::kGold) == 150);
  REQUIRE_FALSE(chest.IsDungeonRewardReady());

  // The same grant sent again changes nothing; another grant is refused.
  chest.ConfigureDungeonReward(apply.dump());
  REQUIRE(chest.GetInventory().GetItemCount(M::kGold) == 150);
  auto other = apply;
  other["grantId"] = "grant-b";
  REQUIRE_THROWS(chest.ConfigureDungeonReward(other.dump()));
  // Prepare for the same run again never clears a grant already put in.
  chest.ConfigureDungeonReward(M::Reward("prepare").dump());
  REQUIRE(chest.GetInventory().GetItemCount(M::kIronDagger) == 2);

  REQUIRE_THROWS(chest.ConfigureDungeonReward(M::Reward("open", "grant-b").dump()));
  auto otherRun = M::Reward("open", "grant-a");
  otherRun["runId"] = "run-2";
  REQUIRE_THROWS(chest.ConfigureDungeonReward(otherRun.dump()));
  REQUIRE_FALSE(chest.IsDungeonRewardReady());
  chest.ConfigureDungeonReward(M::Reward("open", "grant-a").dump());
  REQUIRE(chest.IsDungeonRewardReady());

  auto saved = nlohmann::json::parse(chest.GetDynamicFields().GetValueDump(
    MpObjectReference::kDungeonRewardProperty));
  REQUIRE(saved == nlohmann::json{ { "runId", "run-1" },
                                   { "grantId", "grant-a" },
                                   { "ready", true } });
}

TEST_CASE("A dungeon reward refuses a bad entry list whole",
          "[MechanicsPackage][DungeonReward][espm]")
{
  PartOne p;
  p.AttachEspm(&GetEspmLoader());
  REQUIRE(p.worldState.LookupFormById(M::kBanditChest));
  auto& chest = p.worldState.GetFormAt<MpObjectReference>(M::kBanditChest);
  chest.ConfigureDungeonReward(M::Reward("prepare").dump());

  auto apply = M::Reward("apply", "grant-a");
  apply["entries"] = nlohmann::json::array();
  for (int i = 0; i < 65; ++i) {
    apply["entries"].push_back({ { "baseId", M::kGold }, { "count", 1 } });
  }
  REQUIRE_THROWS(chest.ConfigureDungeonReward(apply.dump()));
  apply["entries"] = { { { "baseId", M::kGold }, { "count", 1 } },
                       { { "baseId", M::kIronDagger }, { "count", 0 } } };
  REQUIRE_THROWS(chest.ConfigureDungeonReward(apply.dump()));
  REQUIRE(chest.GetInventory().IsEmpty());
  REQUIRE_THROWS(chest.ConfigureDungeonReward(M::Reward("sideways").dump()));

  // A person is no reward chest.
  p.CreateActor(M::kPerson, { 0, 0, 0 }, 0, 0x3c);
  REQUIRE_THROWS(p.worldState.GetFormAt<MpObjectReference>(M::kPerson)
                   .ConfigureDungeonReward(M::Reward("prepare").dump()));
}

TEST_CASE("A persistence fence passes once the batch that carries its "
          "references is saved, and waits through a failed one",
          "[MechanicsPackage][PersistenceFence]")
{
  PartOne p;
  REQUIRE_FALSE(p.worldState.SupportsPersistenceFences());
  p.CreateActor(M::kPerson, { 0, 0, 0 }, 0, 0x3c, 77);
  REQUIRE_THROWS(p.worldState.BeginPersistenceFence({ M::kPerson }));

  auto storage = std::make_shared<M::FenceStorage>();
  p.AttachSaveStorage(storage);
  REQUIRE(p.worldState.SupportsPersistenceFences());
  REQUIRE_THROWS(p.worldState.BeginPersistenceFence({}));
  REQUIRE_THROWS(p.worldState.BeginPersistenceFence({ M::kPerson, M::kPerson }));
  REQUIRE_THROWS(p.worldState.BeginPersistenceFence({ 0xff00ffff }));

  const auto ticket = p.worldState.BeginPersistenceFence({ M::kPerson });
  REQUIRE(ticket != 0);
  REQUIRE_FALSE(p.worldState.PollPersistenceFence(ticket));
  p.Tick();
  REQUIRE(storage->Carries(77));
  REQUIRE_FALSE(p.worldState.PollPersistenceFence(ticket));

  storage->answer = M::FenceStorage::Answer::Failed;
  p.Tick();
  REQUIRE_FALSE(p.worldState.PollPersistenceFence(ticket));

  // The failed batch goes again whole, and its save is the one that counts.
  for (int i = 0; i < 4 && !storage->outcome; ++i) {
    p.Tick();
  }
  REQUIRE(storage->Carries(77));
  storage->answer = M::FenceStorage::Answer::Saved;
  p.Tick();
  REQUIRE(p.worldState.PollPersistenceFence(ticket));

  p.worldState.CancelPersistenceFence(ticket);
  REQUIRE_THROWS(p.worldState.PollPersistenceFence(ticket));
}

TEST_CASE("A persistence fence is spoiled when its reference is replaced",
          "[MechanicsPackage][PersistenceFence]")
{
  PartOne p;
  auto storage = std::make_shared<M::FenceStorage>();
  p.AttachSaveStorage(storage);
  p.CreateActor(M::kPerson, { 0, 0, 0 }, 0, 0x3c, 78);
  const auto ticket = p.worldState.BeginPersistenceFence({ M::kPerson });
  p.DestroyActor(M::kPerson);
  p.CreateActor(M::kPerson, { 0, 0, 0 }, 0, 0x3c, 78);
  REQUIRE_THROWS(p.worldState.PollPersistenceFence(ticket));
}
