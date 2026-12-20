#include "FormCallbacks.h"
#include "TestUtils.hpp"
#include "WorldState.h"
#include <algorithm>
#include <set>

// Thornswood #5814. A trade sets two people's packs. Set one at a time, the
// first pack's save request and send to its owner come after that pack is
// set, so a throw there left one pack written and the other not.
// MpObjectReference::SetInventoriesTogether sets both or neither.

namespace {
constexpr uint32_t kGiver = 0xff000abc, kTaker = 0xff000abd;

class CapturingStorage
  : public Viet::ISaveStorage<MpChangeForm, FormDesc, std::vector<FormDesc>>
{
public:
  std::vector<std::optional<MpChangeForm>> submitted;
  uint32_t upserts = 0;

  void IterateSync(const IterateSyncCallback&) override {}
  void Upsert(std::vector<std::optional<MpChangeForm>>&& forms,
              const UpsertCallback& cb) override
  {
    submitted.insert(submitted.end(), forms.begin(), forms.end());
    ++upserts;
    cb();
  }
  bool SupportsUpsertOutcomes() const noexcept override { return true; }
  void UpsertWithOutcome(std::vector<std::optional<MpChangeForm>>&& forms,
                         const UpsertOutcomeCallback& cb) override
  {
    Upsert(std::move(forms), [cb] { cb(nullptr); });
  }
  void Iterate(const IterateCallback& cb,
               const std::optional<std::vector<FormDesc>>&) override
  {
    cb({});
  }
  uint32_t GetNumFinishedUpserts() const override { return upserts; }
  uint32_t GetNumFinishedIterates() const override { return 0; }
  void Tick() override {}
  bool GetRecycledChangeFormsBuffer(
    std::vector<std::optional<MpChangeForm>>&) override
  {
    return false;
  }
  const std::string& GetName() const override
  {
    static const std::string name = "capturing";
    return name;
  }

  const MpChangeForm* Row(uint32_t profileId) const
  {
    auto found = std::find_if(submitted.begin(), submitted.end(),
      [&](const auto& form) { return form && form->profileId == profileId; });
    return found == submitted.end() ? nullptr : &**found;
  }
  size_t RowsOf(uint32_t profileId) const
  {
    return std::count_if(submitted.begin(), submitted.end(),
      [&](const auto& form) { return form && form->profileId == profileId; });
  }
};

Inventory Pack(uint32_t gold, uint32_t swords)
{
  Inventory inv;
  inv.entries.emplace_back(0xf, gold);
  if (swords) {
    inv.entries.emplace_back(0x12eb7, swords);
  }
  return inv;
}

// Two people whose sends throw while `refuse` names them.
struct Fixture
{
  PartOne server;
  std::shared_ptr<CapturingStorage> storage =
    std::make_shared<CapturingStorage>();
  std::set<uint32_t> refuse;

  Fixture()
  {
    AttachSkyrimFiles(server);
    server.AttachSaveStorage(storage);
    auto callbacks = server.CreateFormCallbacks();
    const auto send = callbacks.sendToUserDeferred;
    callbacks.sendToUserDeferred = [this, send](auto actor, auto& message,
                                                auto reliable, auto channel,
                                                auto overwrite) {
      if (refuse.count(actor->GetFormId())) {
        throw std::runtime_error("injected send failure");
      }
      send(actor, message, reliable, channel, overwrite);
    };
    int profile = 41;
    for (auto id : { kGiver, kTaker }) {
      server.worldState.AddForm(
        std::make_unique<MpActor>(
          LocationalData{ { 1, 1, 1 }, {}, FormDesc::Tamriel() }, callbacks,
          0x7),
        id);
      Actor(id).RegisterProfileId(++profile);
    }
    Actor(kGiver).SetInventory(Pack(100, 1));
    Actor(kTaker).SetInventory(Pack(50, 0));
    server.Tick();
    storage->submitted.clear();
  }

  MpActor& Actor(uint32_t id)
  {
    return server.worldState.GetFormAt<MpActor>(id);
  }
};
}

TEST_CASE("THORNSWOOD: bow capacity fences all pack mutations and paid delivery",
          "[set-inventories-together][espm]")
{
  Fixture f;
  auto& giver = f.Actor(kGiver);
  auto& taker = f.Actor(kTaker);
  constexpr uint32_t bow = 0x13985;
  constexpr uint32_t longBow = 0x3b562;
  auto one = Pack(50, 0);
  one.AddItem(bow, 1);
  taker.SetInventory(one);
  auto give = Pack(100, 1);
  give.AddItem(bow, 1);
  giver.SetInventory(give);
  taker.SetPropertyValueDump("thornswoodCharacter", R"({"bowPolicy":1,"unlocks":{}})", false, false);
  auto two = one;
  two.AddItem(longBow, 1);
  auto stacked = one;
  stacked.AddItem(bow, 1);
  REQUIRE_THROWS(taker.AddItem(bow, 1));
  REQUIRE_THROWS(taker.AddItems({ Inventory::Entry(longBow, 1) }));
  REQUIRE_THROWS(taker.SetInventory(two));
  REQUIRE_THROWS(taker.CompareAndSetInventory(one, "null", stacked, 1));
  REQUIRE_THROWS(giver.RemoveItem(bow, 1, &taker));
  REQUIRE_THROWS(MpObjectReference::SetInventoriesTogether(giver, Pack(100, 1), taker, stacked));
  REQUIRE(giver.GetInventory().ToJson() == give.ToJson());
  REQUIRE(taker.GetInventory().ToJson() == one.ToJson());
  REQUIRE(taker.GetInventoryReceiptDump() == "null");
  taker.SetPropertyValueDump("thornswoodCharacter", R"({"bowPolicy":1,"unlocks":{"bow":1}})", false, false);
  auto debit = one;
  debit.RemoveItems({ Inventory::Entry(0xf, 10) });
  MpObjectReference::InventoryPropertyChange reserve{
    "thornswoodBowReservation", "null", "1", 0, std::nullopt };
  REQUIRE(taker.CompareAndSetInventory(one, "null", debit, 1, &reserve));
  REQUIRE_THROWS(taker.AddItem(longBow, 1));
  auto delivered = debit;
  delivered.AddItem(bow, 1);
  MpObjectReference::InventoryPropertyChange finish{
    "thornswoodBowReservation", "1", "null", 0, std::nullopt };
  REQUIRE(taker.CompareAndSetInventory(debit, taker.GetInventoryReceiptDump(), delivered, 2, &finish));
  REQUIRE(taker.GetInventory().GetItemCount(bow) == 2);
  REQUIRE_THROWS(taker.AddItem(bow, 1));
  // An old character with two bows and no unlock can store a bow without
  // losing existing gear. Unrelated changes to the overfull pack still work.
  taker.SetPropertyValueDump("thornswoodCharacter", R"({"bowPolicy":1,"unlocks":{}})", false, false);
  taker.AddItem(0xf, 1);
  taker.RemoveItem(bow, 1, nullptr);
  REQUIRE_THROWS(taker.AddItem(bow, 1));
}

TEST_CASE("One pack at a time: a throw after the first leaves half a trade",
          "[set-inventories-together][espm]")
{
  // The cause, measured: SetInventory throws from the send after its pack
  // is set, and the second write never runs.
  Fixture f;
  f.refuse.insert(kGiver);
  REQUIRE_THROWS(f.Actor(kGiver).SetInventory(Pack(100, 0)));
  REQUIRE(f.Actor(kGiver).GetInventory().ToJson() == Pack(100, 0).ToJson());
  REQUIRE(f.Actor(kTaker).GetInventory().ToJson() == Pack(50, 0).ToJson());
}

TEST_CASE("Two packs are set together even when telling an owner throws",
          "[set-inventories-together][espm]")
{
  Fixture f;
  // The giver's last write is still queued, so the together write has to
  // replace a queued snapshot as well as add a new one.
  f.Actor(kGiver).SetInventory(Pack(90, 1));
  f.refuse.insert(kGiver);
  REQUIRE(MpObjectReference::SetInventoriesTogether(
    f.Actor(kGiver), Pack(110, 0), f.Actor(kTaker), Pack(40, 1)));
  REQUIRE(f.Actor(kGiver).GetInventory().ToJson() == Pack(110, 0).ToJson());
  REQUIRE(f.Actor(kTaker).GetInventory().ToJson() == Pack(40, 1).ToJson());

  f.server.Tick();
  REQUIRE(f.storage->upserts >= 2);
  REQUIRE(f.storage->RowsOf(42) == 1);
  REQUIRE(f.storage->RowsOf(43) == 1);
  REQUIRE(f.storage->Row(42)->inv.ToJson() == Pack(110, 0).ToJson());
  REQUIRE(f.storage->Row(43)->inv.ToJson() == Pack(40, 1).ToJson());
}

TEST_CASE("A completed direct sale and its seller statistics share both saved packs",
          "[set-inventories-together][espm]")
{
  Fixture f;
  auto& giver = f.Actor(kGiver);
  auto& taker = f.Actor(kTaker);
  constexpr const char* property = "thornswoodCommittedActivity";
  f.refuse.insert(kGiver);
  REQUIRE(MpObjectReference::SetInventoriesTogether(
    giver, Pack(110, 0), taker, Pack(40, 1), 1));
  auto first = nlohmann::json::parse(giver.GetDynamicFields().GetValueDump(property));
  REQUIRE(first["sold"] == 1);
  REQUIRE(first["saleGold"] == 10);
  REQUIRE(taker.GetDynamicFields().GetValueDump(property) == "null");
  f.server.Tick();
  REQUIRE(nlohmann::json::parse(f.storage->Row(42)->dynamicFields.GetValueDump(property)) == first);
  REQUIRE_THROWS(MpObjectReference::SetInventoriesTogether(
    giver, Pack(110, 0), taker, Pack(40, 1), 1));
  REQUIRE(giver.GetDynamicFields().GetValueDump(property) == first.dump());
  // Inspect the next save batch, not the earlier captured snapshot for this profile.
  f.storage->submitted.clear();
  REQUIRE(MpObjectReference::SetInventoriesTogether(
    giver, Pack(100, 1), taker, Pack(50, 0), 2));
  auto second = nlohmann::json::parse(taker.GetDynamicFields().GetValueDump(property));
  REQUIRE(second["sold"] == 1);
  REQUIRE(second["saleGold"] == 10);
  REQUIRE(MpObjectReference::SetInventoriesTogether(
    giver, Pack(103, 0), taker, Pack(45, 0), 3));
  first = nlohmann::json::parse(giver.GetDynamicFields().GetValueDump(property));
  REQUIRE(first["sold"] == 2);
  REQUIRE(first["saleGold"] == 13);
  f.server.Tick();
  REQUIRE(nlohmann::json::parse(f.storage->Row(42)->dynamicFields.GetValueDump(property)) == first);
}

TEST_CASE("A refused together write changes neither pack nor queues a save",
          "[set-inventories-together][espm]")
{
  Fixture f;
  auto& giver = f.Actor(kGiver);
  REQUIRE_THROWS(MpObjectReference::SetInventoriesTogether(
    giver, Pack(1, 0), giver, Pack(2, 0)));

  // A form the world does not hold is in no world of the giver's.
  MpActor stray(LocationalData{ { 1, 1, 1 }, {}, FormDesc::Tamriel() },
                FormCallbacks::DoNothing(), 0x7);
  REQUIRE_THROWS(MpObjectReference::SetInventoriesTogether(
    giver, Pack(1, 0), stray, Pack(2, 0)));

  REQUIRE(giver.GetInventory().ToJson() == Pack(100, 1).ToJson());
  REQUIRE(f.Actor(kTaker).GetInventory().ToJson() == Pack(50, 0).ToJson());
  f.server.Tick();
  REQUIRE(f.storage->RowsOf(42) == 0);
  REQUIRE(f.storage->RowsOf(43) == 0);
}

TEST_CASE("A worn piece given away leaves the giver's equipment record",
          "[set-inventories-together][espm]")
{
  Fixture f;
  auto& giver = f.Actor(kGiver);
  Equipment worn;
  Inventory::ExtraData extras;
  extras.worn_ = true;
  worn.inv.entries.emplace_back(0x12eb7, 1, extras);
  giver.SetEquipment(worn);
  REQUIRE(MpObjectReference::SetInventoriesTogether(
    giver, Pack(100, 0), f.Actor(kTaker), Pack(50, 1)));
  REQUIRE(giver.GetEquipment().inv.entries.empty());
  f.server.Tick();
  REQUIRE(f.storage->Row(42)->equipment.inv.entries.empty());
}
