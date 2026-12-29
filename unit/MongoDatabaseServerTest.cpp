// The MongoDB driver against a real mongod (Thornswood #6237).
//
// These run when SKYMP_TEST_MONGO_URI names a mongod (Thornswood PR Linux
// starts one beside the tests and sets it), and SKIP when it is not set, as
// on a machine with no mongod. Each test uses a database of its own, made from
// a random name, and drops it at the end.
#include "MpChangeForms.h"
#include "TestUtils.hpp" // DumpChangeForm
#include "database_drivers/MongoDatabase.h"
#include "database_drivers/utils/StableIds.h"
#include <catch2/catch_all.hpp>
#include <cstdlib>
#include <random>
#include <set>
#include <spdlog/spdlog.h>

#ifndef NO_MONGO
#  include <bsoncxx/builder/basic/document.hpp>
#  include <bsoncxx/builder/basic/kvp.hpp>
#  include <bsoncxx/json.hpp>
#  include <mongocxx/client.hpp>
#  include <mongocxx/instance.hpp>
#  include <mongocxx/uri.hpp>
#endif

namespace {
using Database =
  Viet::IDatabase<MpChangeForm, FormDesc, std::vector<FormDesc>>;

const char* MongoUri()
{
  const char* uri = std::getenv("SKYMP_TEST_MONGO_URI");
  return (uri && *uri) ? uri : nullptr;
}

std::string RandomName(const char* prefix)
{
  static std::mt19937_64 rng{ std::random_device{}() };
  return std::string(prefix) + std::to_string(rng() % 1000000000000ull);
}

MpChangeForm Form(const char* desc, int32_t profileId = -1, float x = 0)
{
  MpChangeForm res;
  res.formDesc = FormDesc::FromString(desc);
  res.profileId = profileId;
  res.position = { x, 2.5f, -3.75f };
  return res;
}

std::vector<MpChangeForm> All(Database& db)
{
  std::vector<MpChangeForm> res;
  db.Iterate([&](const MpChangeForm& f) { res.push_back(f); }, std::nullopt);
  return res;
}

#ifndef NO_MONGO
struct ScopedMongoDatabase
{
  explicit ScopedMongoDatabase(const char* prefix)
    : name(RandomName(prefix))
  {
  }
  ~ScopedMongoDatabase()
  {
    try {
      mongocxx::instance::current();
      mongocxx::client client{ mongocxx::uri{ MongoUri() } };
      client[name].drop();
    } catch (...) {
    }
  }
  std::shared_ptr<MongoDatabase> Open(
    const espm::LoadOrder& order =
      espm::LoadOrder::FullPlugins({ "Skyrim.esm" }),
    std::vector<std::string> forgetPlugins = {}) const
  {
    return std::make_shared<MongoDatabase>(
      MongoUri(), name,
      std::make_shared<const StableIds>(order, std::move(forgetPlugins)));
  }
  const std::string name;
};
#endif
}

#define SKIP_WITHOUT_MONGO()                                                  \
  if (!MongoUri()) {                                                          \
    SKIP("SKYMP_TEST_MONGO_URI is not set, so no mongod to test against");    \
  }

#ifndef NO_MONGO

TEST_CASE("MongoDB driver makes the formDesc and profileId indexes",
          "[MongoDatabaseServer]")
{
  SKIP_WITHOUT_MONGO();
  ScopedMongoDatabase scoped("tw_index_");
  auto db = scoped.Open();

  std::map<std::string, MongoDatabase::IndexInfo> byName;
  for (auto& index : db->ListIndexes()) {
    byName[index.name] = index;
  }
  REQUIRE(byName.count("formDesc_unique"));
  REQUIRE(byName["formDesc_unique"].unique);
  REQUIRE(byName["formDesc_unique"].keyJson.find("\"formDesc\"") !=
          std::string::npos);
  REQUIRE(byName.count("profileId"));
  REQUIRE(!byName["profileId"].unique);

  // A second start finds them there and makes nothing new.
  auto again = scoped.Open();
  REQUIRE(again->ListIndexes().size() == byName.size());
  REQUIRE(db->SupportsDurableUpsert());
}

TEST_CASE("MongoDB driver keeps a form whole, the way the file driver does",
          "[MongoDatabaseServer]")
{
  SKIP_WITHOUT_MONGO();
  ScopedMongoDatabase scoped("tw_whole_");
  auto db = scoped.Open();

  auto named = Form("1", 7);
  named.displayName = "Brynja";
  named.setNodeScale = std::map<std::string, float>{ { "NPC Head", 1.25f } };
  REQUIRE(db->Upsert({ named }) == 1);
  REQUIRE(DumpChangeForm(All(*db).at(0)) == DumpChangeForm(named));

  // The optional fields go away: a $set would have kept the old ones.
  auto plain = Form("1", 7);
  REQUIRE(db->Upsert({ plain }) == 1);
  auto back = All(*db);
  REQUIRE(back.size() == 1);
  REQUIRE(!back[0].displayName.has_value());
  REQUIRE(!back[0].setNodeScale.has_value());
  REQUIRE(DumpChangeForm(back[0]) == DumpChangeForm(plain));
}

TEST_CASE(
  "MongoDB driver takes the last copy of a form named twice in a batch",
  "[MongoDatabaseServer]")
{
  SKIP_WITHOUT_MONGO();
  ScopedMongoDatabase scoped("tw_twice_");
  auto db = scoped.Open();

  REQUIRE(db->Upsert({ Form("5", -1, 1), Form("6"), Form("5", -1, 9) }) == 3);
  auto back = All(*db);
  REQUIRE(back.size() == 2);
  REQUIRE(back[0].formDesc.ToString() == "5");
  REQUIRE(back[0].position[0] == 9);
}

TEST_CASE("MongoDB driver loads in formDesc order, filtered or not",
          "[MongoDatabaseServer]")
{
  SKIP_WITHOUT_MONGO();
  ScopedMongoDatabase scoped("tw_order_");
  auto db = scoped.Open();

  std::vector<std::optional<MpChangeForm>> batch;
  std::set<std::string> expected;
  for (int i = 0; i < 2500; ++i) {
    char desc[32];
    snprintf(desc, sizeof desc, "%x:Skyrim.esm", 0x10000 + i * 7);
    batch.push_back(Form(desc, i % 3 == 0 ? i : -1, float(i)));
    expected.insert(FormDesc::FromString(desc).ToString());
  }
  REQUIRE(db->Upsert(std::move(batch)) == 2500);

  std::vector<std::string> seen;
  for (auto& f : All(*db)) {
    seen.push_back(f.formDesc.ToString());
  }
  REQUIRE(seen.size() == 2500);
  REQUIRE(std::is_sorted(seen.begin(), seen.end()));
  REQUIRE(std::set<std::string>(seen.begin(), seen.end()) == expected);

  std::vector<FormDesc> filter{ FormDesc::FromString("10007:Skyrim.esm"),
                                FormDesc::FromString("10000:Skyrim.esm"),
                                FormDesc::FromString("ffffff:Skyrim.esm") };
  std::vector<std::string> filtered;
  db->Iterate(
    [&](const MpChangeForm& f) { filtered.push_back(f.formDesc.ToString()); },
    filter);
  REQUIRE(filtered ==
          std::vector<std::string>{ "10000:Skyrim.esm", "10007:Skyrim.esm" });
}

TEST_CASE("MongoDB driver refuses to start on a form kept twice",
          "[MongoDatabaseServer]")
{
  SKIP_WITHOUT_MONGO();
  ScopedMongoDatabase scoped("tw_dup_");
  {
    using bsoncxx::builder::basic::kvp;
    using bsoncxx::builder::basic::make_document;
    mongocxx::instance::current();
    mongocxx::client client{ mongocxx::uri{ MongoUri() } };
    auto collection = client[scoped.name]["changeForms"];
    collection.insert_one(make_document(kvp("formDesc", "1")));
    collection.insert_one(make_document(kvp("formDesc", "1")));
  }
  REQUIRE_THROWS_WITH(scoped.Open(),
                      Catch::Matchers::ContainsSubstring("kept twice"));
}

TEST_CASE("MongoDB driver keeps a character's items through a load order "
          "change",
          "[MongoDatabaseServer]")
{
  SKIP_WITHOUT_MONGO();
  ScopedMongoDatabase scoped("tw_order_change_");
  auto before = espm::LoadOrder::FullPlugins({ "Skyrim.esm", "Sword.esp" });
  auto after =
    espm::LoadOrder::FullPlugins({ "Skyrim.esm", "New.esp", "Sword.esp" });

  auto f = Form("14", 42);
  f.inv.AddItem(FormDesc::FromString("801:Sword.esp").ToFormId(before), 1);
  f.inv.AddItem(0xf, 300);
  f.learnedSpells.LearnSpell(
    FormDesc::FromString("805:Sword.esp").ToFormId(before));
  REQUIRE(scoped.Open(before)->Upsert({ f }) == 1);

  auto back = All(*scoped.Open(after));
  REQUIRE(back.size() == 1);
  std::set<std::string> items;
  for (auto& entry : back[0].inv.entries) {
    items.insert(FormDesc::FromFormId(entry.baseId, after).ToString());
  }
  REQUIRE(items == std::set<std::string>{ "801:Sword.esp", "f:Skyrim.esm" });
  REQUIRE(back[0].learnedSpells.GetLearnedSpells() ==
          std::vector<uint32_t>{
            FormDesc::FromString("805:Sword.esp").ToFormId(after) });
}

// Thornswood #10948: Dev's start of build 1.3.328 stopped on the first form
// of a forgotten plugin that held an item ("failed to get key 'baseId'",
// INCORRECT_TYPE), because the driver read the form before it dropped it.
TEST_CASE("MongoDB driver drops a forgotten plugin's form that holds items "
          "without reading it",
          "[MongoDatabaseServer]")
{
  SKIP_WITHOUT_MONGO();
  ScopedMongoDatabase scoped("tw_forgotten_form_");
  auto before = espm::LoadOrder::FullPlugins(
    { "Skyrim.esm", "Arena - Markarth Side.esp", "Sword.esp" });
  auto after = espm::LoadOrder::FullPlugins({ "Skyrim.esm", "Sword.esp" });

  // A chest the gone plugin placed, with a Skyrim.esm item and one of a
  // plugin still loaded in it, and a character after it in formDesc order.
  auto chest = Form("10e4c6:Arena - Markarth Side.esp");
  chest.inv.AddItem(0xf, 25);
  chest.inv.AddItem(FormDesc::FromString("801:Sword.esp").ToFormId(before), 1);
  auto person = Form("ff000014", 42);
  person.inv.AddItem(0xf, 300);
  REQUIRE(scoped.Open(before)->Upsert({ chest, person }) == 2);

  auto back = All(*scoped.Open(after, { "Arena - Markarth Side.esp" }));
  REQUIRE(back.size() == 1);
  REQUIRE(back[0].formDesc.ToString() == "ff000014");
  REQUIRE(back[0].profileId == 42);
  REQUIRE(back[0].inv.GetItemCount(0xf) == 300);
}

#endif
