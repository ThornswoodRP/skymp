// The ids inside a saved form are kept by plugin, so a load order change
// cannot shift them (Thornswood #6237, database_drivers/utils/StableIds.h).
// No game data and no database: the load orders are lists of names.
#include "database_drivers/utils/StableIds.h"
#include "Inventory.h"
#include "MpChangeForms.h"
#include "TestUtils.hpp" // DumpChangeForm
#include "libespm/LoadOrder.h"
#include <catch2/catch_all.hpp>
#include <nlohmann/json.hpp>

using Catch::Matchers::ContainsSubstring;

namespace {
// Each name ending in ".esl" is light, every other one full, the way the
// game counts them: each kind from 0, in load order.
espm::LoadOrder Order(std::vector<std::string> names)
{
  std::vector<espm::PluginSlot> slots;
  uint16_t full = 0, light = 0;
  for (auto& name : names) {
    bool isLight = name.size() > 4 && name.substr(name.size() - 4) == ".esl";
    slots.push_back({ isLight, isLight ? light++ : full++ });
  }
  return espm::LoadOrder(std::move(names), std::move(slots));
}

// The order a world was saved under, and the same plugins after a new full
// plugin went in front of Sword.esp and a new light one in front of
// Beards.esl. Every id from Sword.esp and Beards.esl moves.
const auto kBefore = Order({ "Skyrim.esm", "Sword.esp", "Beards.esl" });
const auto kAfter = Order(
  { "Skyrim.esm", "New.esp", "Sword.esp", "NewLight.esl", "Beards.esl" });

uint32_t Id(const espm::LoadOrder& order, const char* desc)
{
  return FormDesc::FromString(desc).ToFormId(order);
}

Inventory::Made Brew(const espm::LoadOrder& order)
{
  Inventory::Made made;
  made.name = "Sword Oil";
  made.effects.push_back({ Id(order, "3eb15:Skyrim.esm"), 10.f, 0, 30 });
  made.effects.push_back({ Id(order, "812:Sword.esp"), 2.5f, 0, 60 });
  return made;
}

Inventory::MadeEnchantment Enchant(const espm::LoadOrder& order)
{
  Inventory::MadeEnchantment enchantment;
  enchantment.weapon = true;
  enchantment.effects.push_back({ Id(order, "813:Sword.esp"), 5.f, 0, 1 });
  return enchantment;
}

// A character holding something from every kind of plugin, in every field
// that keeps an id, under the given order.
MpChangeForm Character(const espm::LoadOrder& order)
{
  MpChangeForm f;
  f.recType = MpChangeForm::ACHR;
  f.formDesc = FormDesc::FromString("14");
  f.profileId = 42;

  f.inv.AddItem(Id(order, "f:Skyrim.esm"), 300); // gold
  f.inv.AddItem(Id(order, "801:Sword.esp"), 1);

  Inventory::ExtraData poisoned;
  poisoned.poisonId = Id(order, "802:Sword.esp");
  poisoned.poisonCount = 3;
  f.inv.AddItems({ { Id(order, "803:Sword.esp"), 1, poisoned } });

  // Thornswood #10529: a dagger with a brewed poison on its blade.
  Inventory::ExtraData blade;
  blade.madePoison = Brew(order);
  blade.madePoison->poison = true;
  blade.poisonId = Inventory::MadeBaseId(*blade.madePoison);
  blade.poisonCount = 1;
  f.inv.AddItems({ { Id(order, "1397e:Skyrim.esm"), 1, blade } });

  Inventory::ExtraData bottle;
  bottle.made = Brew(order);
  f.inv.AddItems({ { Inventory::MadeBaseId(*bottle.made), 2, bottle } });

  Inventory::ExtraData enchanted;
  enchanted.madeEnchantment = Enchant(order);
  enchanted.enchantmentId =
    Inventory::MadeEnchantmentId(*enchanted.madeEnchantment);
  enchanted.worn_ = true;
  f.inv.AddItems({ { Id(order, "804:Sword.esp"), 1, enchanted } });

  f.equipment.inv.AddItems({ { Id(order, "804:Sword.esp"), 1, enchanted } });
  f.equipment.leftSpell = Id(order, "805:Sword.esp");
  f.equipment.rightSpell = Id(order, "2b96b:Skyrim.esm");

  f.learnedSpells.LearnSpell(Id(order, "805:Sword.esp"));
  f.learnedSpells.LearnSpell(Id(order, "12fcd:Skyrim.esm"));

  nlohmann::json appearance = {
    { "isFemale", false },
    { "raceId", Id(order, "13746:Skyrim.esm") },
    { "weight", 50 },
    { "skinColor", 0 },
    { "hairColor", 0 },
    { "headpartIds",
      { Id(order, "827:Beards.esl"), Id(order, "838:Beards.esl"),
        Id(order, "e44:Skyrim.esm") } },
    { "headTextureSetId", Id(order, "806:Sword.esp") },
    { "options", nlohmann::json::array() },
    { "presets", nlohmann::json::array() },
    { "tints", nlohmann::json::array() },
    { "name", "Brynja" }
  };
  f.appearanceDump = appearance.dump();
  return f;
}

std::string Stored(const MpChangeForm& f, const StableIds& ids)
{
  auto j = MpChangeForm::ToJson(f);
  StableIds::Notes notes;
  ids.Encode(j, notes);
  REQUIRE(notes.empty());
  return j.dump();
}

MpChangeForm Loaded(const std::string& stored, const StableIds& ids,
                    StableIds::Notes* outNotes = nullptr)
{
  auto j = nlohmann::json::parse(stored);
  StableIds::Notes notes;
  ids.Decode(j, notes);
  if (outNotes) {
    *outNotes = notes;
  }
  simdjson::dom::parser parser;
  auto dump = j.dump();
  auto element = parser.parse(dump).value();
  return MpChangeForm::JsonToChangeForm(element);
}

}

TEST_CASE("Stable ids: a save reads back the same under the same order",
          "[StableIds]")
{
  StableIds ids(kBefore, {});
  auto f = Character(kBefore);
  REQUIRE(DumpChangeForm(Loaded(Stored(f, ids), ids)) == DumpChangeForm(f));
}

TEST_CASE("Stable ids: a load order change keeps every item, spell, head "
          "part, race and made id on the same form",
          "[StableIds]")
{
  auto stored = Stored(Character(kBefore), StableIds(kBefore, {}));

  // What the database keeps names plugins, not load order positions.
  REQUIRE_THAT(stored, ContainsSubstring("\"801:Sword.esp\""));
  REQUIRE_THAT(stored, ContainsSubstring("\"827:Beards.esl\""));
  REQUIRE_THAT(stored, ContainsSubstring("\"baseId\":\"made\""));
  REQUIRE_THAT(stored, ContainsSubstring("\"enchantmentId\":\"made\""));
  REQUIRE_THAT(stored, ContainsSubstring("\"poisonId\":\"made\""));

  // Read under the new order, it is the character as the new order gives
  // it: every id moved with its plugin, and the made ids are the hashes of
  // the moved effects.
  auto loaded = Loaded(stored, StableIds(kAfter, {}));
  auto expected = Character(kAfter);
  REQUIRE(DumpChangeForm(loaded) == DumpChangeForm(expected));

  // And it is not what the old ids would have said.
  REQUIRE(Id(kAfter, "801:Sword.esp") != Id(kBefore, "801:Sword.esp"));
  REQUIRE(Id(kAfter, "827:Beards.esl") != Id(kBefore, "827:Beards.esl"));
  REQUIRE(Inventory::MadeBaseId(Brew(kAfter)) !=
          Inventory::MadeBaseId(Brew(kBefore)));
}

// Thornswood #7489: Encode writes every id a loaded plugin owns as a
// descriptor, so a change form holding one as a number was saved before the
// encoder, and both worlds were set aside at the wipe.
TEST_CASE("Stable ids: a change form with a raw plugin id stops the load and "
          "says which",
          "[StableIds]")
{
  StableIds ids(kBefore, {});
  auto raw = MpChangeForm::ToJson(Character(kBefore)).dump();
  REQUIRE_THAT(raw, !ContainsSubstring("Sword.esp\""));
  REQUIRE_THROWS_WITH(Loaded(raw, ids),
                      ContainsSubstring("inv entry 0 baseId") &&
                        ContainsSubstring("is the raw id") &&
                        ContainsSubstring("which Skyrim.esm owns"));

  // Each field on its own, so none of them is read as a number.
  const auto stored = nlohmann::json::parse(Stored(Character(kBefore), ids));
  const auto sword = Id(kBefore, "805:Sword.esp");
  const auto beard = Id(kBefore, "827:Beards.esl");
  const std::vector<std::pair<std::string, nlohmann::json::json_pointer>>
    fields{ { "leftSpell",
              nlohmann::json::json_pointer("/equipmentDump/leftSpell") },
            { "learned spell",
              nlohmann::json::json_pointer("/learnedSpells/0") },
            { "head part",
              nlohmann::json::json_pointer("/appearanceDump/headpartIds/0") },
            { "equipment entry",
              nlohmann::json::json_pointer(
                "/equipmentDump/inv/entries/0/baseId") } };
  for (const auto& [name, at] : fields) {
    auto j = stored;
    j[at] = name == "head part" ? beard : sword;
    REQUIRE_THROWS_WITH(Loaded(j.dump(), ids),
                        ContainsSubstring(name) &&
                          ContainsSubstring("is the raw id") &&
                          ContainsSubstring("Nothing was changed"));
  }
}

TEST_CASE("Stable ids: the numbers Encode keeps read as numbers",
          "[StableIds]")
{
  StableIds ids(kBefore, {});
  MpChangeForm f;
  f.formDesc = FormDesc::FromString("123");
  f.inv.AddItem(0xff000456, 1); // a form the server made
  f.inv.AddItem(0x05000801, 1); // full index 5: no plugin there
  auto j = MpChangeForm::ToJson(f);
  StableIds::Notes notes;
  ids.Encode(j, notes);
  REQUIRE(DumpChangeForm(Loaded(j.dump(), ids)) == DumpChangeForm(f));
}

TEST_CASE("Stable ids: ids no plugin owns stay numbers", "[StableIds]")
{
  StableIds ids(kBefore, {});
  MpChangeForm f;
  f.formDesc = FormDesc::FromString("123");
  f.inv.AddItem(0xff000456, 1); // a form the server made
  f.inv.AddItem(Id(kBefore, "f:Skyrim.esm"), 5);
  f.inv.AddItem(0x05000801, 1); // full index 5: no plugin there
  auto j = MpChangeForm::ToJson(f);
  StableIds::Notes notes;
  ids.Encode(j, notes);
  REQUIRE(j["inv"]["entries"][0]["baseId"] == 0xff000456);
  REQUIRE(j["inv"]["entries"][1]["baseId"] == "f:Skyrim.esm");
  REQUIRE(j["inv"]["entries"][2]["baseId"] == 0x05000801);
  REQUIRE(notes.size() == 1);
  REQUIRE_THAT(notes[0], ContainsSubstring("5000801"));
}

TEST_CASE("Stable ids: a plugin that is gone stops the load and says which",
          "[StableIds]")
{
  auto stored = Stored(Character(kBefore), StableIds(kBefore, {}));
  auto withoutSword = Order({ "Skyrim.esm", "Beards.esl" });
  REQUIRE_THROWS_WITH(Loaded(stored, StableIds(withoutSword, {})),
                      ContainsSubstring("Sword.esp is not in the server's "
                                        "load order"));
}

TEST_CASE("Stable ids: a forgotten plugin's items, spells and parts are "
          "dropped and said",
          "[StableIds]")
{
  auto stored = Stored(Character(kBefore), StableIds(kBefore, {}));
  auto withoutSword = Order({ "Skyrim.esm", "Beards.esl" });
  StableIds::Notes notes;
  auto f = Loaded(stored, StableIds(withoutSword, { "Sword.esp" }), &notes);
  REQUIRE(!notes.empty());

  // Gold stays; the sword, the poisoned piece and the bottle with a Sword.esp
  // effect go. The enchanted piece is from Sword.esp too. The game's own
  // dagger stays, without the poison somebody mixed from it.
  REQUIRE(f.inv.entries.size() == 2);
  REQUIRE(f.inv.entries[1].baseId == Id(withoutSword, "1397e:Skyrim.esm"));
  REQUIRE(!f.inv.entries[1].poisonId);
  REQUIRE(!f.inv.entries[1].poisonCount);
  REQUIRE(!f.inv.entries[1].madePoison);
  REQUIRE(f.inv.entries[0].baseId == Id(withoutSword, "f:Skyrim.esm"));
  REQUIRE(f.inv.entries[0].count == 300);

  REQUIRE(!f.equipment.leftSpell.has_value());
  REQUIRE(f.equipment.rightSpell == Id(withoutSword, "2b96b:Skyrim.esm"));
  REQUIRE(f.learnedSpells.GetLearnedSpells() ==
          std::vector<uint32_t>{ Id(withoutSword, "12fcd:Skyrim.esm") });

  auto appearance = nlohmann::json::parse(f.appearanceDump);
  REQUIRE(appearance["headpartIds"].size() == 3);
  REQUIRE(appearance["headTextureSetId"] == 0);
}

TEST_CASE("Stable ids: forgetting a plugin the server loads is refused",
          "[StableIds]")
{
  REQUIRE_THROWS_WITH(StableIds(kBefore, { "Sword.esp" }),
                      ContainsSubstring("which the server loads"));
}

// Thornswood #6245: the gamemode keeps whole pack entries in its own saves
// (a merchant's stock, a stall's goods, a cart's load), and they go through
// the same converter, through ScampServer's encodeInventory and
// decodeInventory, with the gamemode's own keys beside the engine's.
TEST_CASE("Stable ids: a pack entry the gamemode keeps moves with its plugin",
          "[StableIds]")
{
  // The entries as the engine writes them (mp.get(actor, 'inventory')),
  // with a key of the gamemode's own on one.
  MpChangeForm f;
  f.inv.AddItem(Id(kBefore, "801:Sword.esp"), 2);
  Inventory::ExtraData bottle;
  bottle.made = Brew(kBefore);
  f.inv.AddItems({ { Inventory::MadeBaseId(*bottle.made), 1, bottle } });
  f.inv.AddItem(0xff000456, 3); // a form the server made
  auto pack = MpChangeForm::ToJson(f)["inv"];
  REQUIRE(pack["entries"].size() == 3);
  // Each entry by its count, which is its own in this pack.
  auto at = [](nlohmann::json& inv, int count) -> nlohmann::json& {
    for (auto& entry : inv["entries"]) {
      if (entry["count"] == count) {
        return entry;
      }
    }
    FAIL("no entry of count " << count);
    return inv;
  };
  at(pack, 1)["thornswoodKept"] = 5;

  StableIds::Notes notes;
  auto stored = pack;
  StableIds(kBefore, {}).EncodeInventory(stored, "merchant stock", notes);
  REQUIRE(notes.empty());
  REQUIRE(at(stored, 2)["baseId"] == "801:Sword.esp");
  REQUIRE(at(stored, 1)["baseId"] == StableIds::kMade);
  REQUIRE(at(stored, 3)["baseId"] == 0xff000456);

  // Under the new order the same pieces, at their new ids, and the
  // gamemode's own key is left alone.
  auto loaded = stored;
  StableIds(kAfter, {}).DecodeInventory(loaded, "merchant stock", notes);
  REQUIRE(notes.empty());
  REQUIRE(at(loaded, 2)["baseId"] == Id(kAfter, "801:Sword.esp"));
  REQUIRE(at(loaded, 1)["baseId"] == Inventory::MadeBaseId(Brew(kAfter)));
  REQUIRE(at(loaded, 1)["thornswoodKept"] == 5);
  REQUIRE(at(loaded, 3)["baseId"] == 0xff000456);

  // A pack saved with numbers reads as it was.
  auto legacy = pack;
  StableIds(kBefore, {}).DecodeInventory(legacy, "merchant stock", notes);
  REQUIRE(legacy == pack);

  // A plugin that is gone names what was being read.
  auto withoutSword = Order({ "Skyrim.esm", "Beards.esl" });
  auto gone = stored;
  REQUIRE_THROWS_WITH(
    StableIds(withoutSword, {}).DecodeInventory(gone, "merchant stock", notes),
    ContainsSubstring("merchant stock entry") &&
      ContainsSubstring("Sword.esp is not in the server's load order"));
}

// Thornswood #7318. Main's world named a character's beard
// "827:McmRecorder.esp", and McmRecorder.esp has no head parts. The beard was
// KhisartinBeards.esp's 0x827, saved on 5 October as the number 0xFE029827,
// a place: light index 0x29, where KhisartinBeards.esp loaded then. From
// 16 November the servers loaded KhisartinBeards.esp at 0x28 and
// McmRecorder.esp at 0x29, and the move to MongoDB wrote the old number by
// the plugin at its place. These are the plugins and places of that case.
namespace {
// Each name in `light` is light (KhisartinBeards.esp and the other two carry
// the ESL flag in their headers), the rest full.
espm::LoadOrder WithLight(std::vector<std::string> names,
                          const std::set<std::string>& light)
{
  std::vector<espm::PluginSlot> slots;
  uint16_t full = 0, lightIndex = 0;
  for (auto& name : names) {
    bool isLight = light.count(name) > 0;
    slots.push_back({ isLight, isLight ? lightIndex++ : full++ });
  }
  return espm::LoadOrder(std::move(names), std::move(slots));
}

// The servers' order from 16 November, light plugins 0x00 to 0x2A, and the
// same order after collection revision 13 took McmRecorder.esp out.
espm::LoadOrder ServersOrder(bool withMcmRecorder)
{
  std::vector<std::string> names{ "Skyrim.esm" };
  std::set<std::string> light;
  for (int i = 0; i < 0x28; ++i) {
    names.push_back("Light" + std::to_string(i) + ".esp");
    light.insert(names.back());
  }
  for (const char* name :
       { "KhisartinBeards.esp", "McmRecorder.esp", "MCMHelper.esp" }) {
    if (!withMcmRecorder && std::string(name) == "McmRecorder.esp") {
      continue;
    }
    names.push_back(name);
    light.insert(name);
  }
  return WithLight(std::move(names), light);
}

MpChangeForm WithHeadParts(std::vector<uint32_t> headparts)
{
  MpChangeForm f;
  f.recType = MpChangeForm::ACHR;
  f.formDesc = FormDesc::FromString("14");
  f.profileId = 42;
  nlohmann::json appearance = { { "isFemale", false },
                                { "raceId", 0x13746 },
                                { "weight", 50 },
                                { "skinColor", 0 },
                                { "hairColor", 0 },
                                { "headpartIds", headparts },
                                { "headTextureSetId", 0 },
                                { "options", nlohmann::json::array() },
                                { "presets", nlohmann::json::array() },
                                { "tints", nlohmann::json::array() },
                                { "name", "Aemon" } };
  f.appearanceDump = appearance.dump();
  return f;
}
}

TEST_CASE("Stable ids: a head part a character picks is saved under the "
          "plugin that holds it",
          "[StableIds]")
{
  const auto servers = ServersOrder(true);
  const auto withoutMcm = ServersOrder(false);
  REQUIRE(Id(servers, "827:KhisartinBeards.esp") == 0xFE028827);
  REQUIRE(Id(servers, "827:McmRecorder.esp") == 0xFE029827);
  REQUIRE(Id(withoutMcm, "827:MCMHelper.esp") == 0xFE029827);

  // The beard picked now: the game, held to the servers' order, gives it
  // 0xFE028827, and the save names it by its plugin.
  auto stored = Stored(WithHeadParts({ Id(servers, "827:KhisartinBeards.esp"),
                                       Id(servers, "e44:Skyrim.esm") }),
                       StableIds(servers, {}));
  REQUIRE_THAT(stored, ContainsSubstring("\"827:KhisartinBeards.esp\""));
  REQUIRE_THAT(stored, !ContainsSubstring("McmRecorder.esp"));

  // Revision 13 takes McmRecorder.esp out and MCMHelper.esp moves to 0x29.
  // The saved beard is still KhisartinBeards.esp's.
  auto loaded = Loaded(stored, StableIds(withoutMcm, { "McmRecorder.esp" }));
  auto appearance = nlohmann::json::parse(loaded.appearanceDump);
  REQUIRE(appearance["headpartIds"] ==
          nlohmann::json({ Id(withoutMcm, "827:KhisartinBeards.esp"),
                           Id(withoutMcm, "e44:Skyrim.esm") }));

  // October's place left in a save as a number is never read as whatever
  // sits at 0x29 now: the load stops and names it.
  auto old = nlohmann::json::parse(stored);
  old["appearanceDump"]["headpartIds"][0] = 0xFE029827;
  REQUIRE_THROWS_WITH(Loaded(old.dump(), StableIds(servers, {})),
                      ContainsSubstring("head part") &&
                        ContainsSubstring("is the raw id"));
}

// Thornswood #9080: whose a stolen item is, and who the gamemode said owns a
// reference, move with their plugins; a character's id stays a number, and
// an owner from a forgotten plugin is dropped, the item nobody's.
TEST_CASE("Stable ids: owners move with their plugins", "[StableIds]")
{
  MpChangeForm f;
  f.formDesc = FormDesc::FromString("123");
  f.recType = MpChangeForm::REFR;
  f.owner = Id(kBefore, "807:Sword.esp");
  Inventory::ExtraData byNpc;
  byNpc.owner = Id(kBefore, "808:Sword.esp");
  Inventory::ExtraData byPerson;
  byPerson.owner = 0xff000123;
  f.inv.AddItems({ { Id(kBefore, "f:Skyrim.esm"), 3, byNpc },
                   { Id(kBefore, "f:Skyrim.esm"), 4, byPerson } });

  auto stored = Stored(f, StableIds(kBefore, {}));
  REQUIRE_THAT(stored, ContainsSubstring("\"owner\":\"807:Sword.esp\""));
  REQUIRE_THAT(stored, ContainsSubstring("\"owner\":\"808:Sword.esp\""));
  REQUIRE_THAT(stored,
               ContainsSubstring("\"owner\":" + std::to_string(0xff000123)));

  auto loaded = Loaded(stored, StableIds(kAfter, {}));
  REQUIRE(loaded.owner == Id(kAfter, "807:Sword.esp"));
  REQUIRE(loaded.inv.entries.size() == 2);
  REQUIRE(loaded.inv.entries[0].owner == Id(kAfter, "808:Sword.esp"));
  REQUIRE(loaded.inv.entries[1].owner == 0xff000123);

  auto withoutSword = Order({ "Skyrim.esm", "Beards.esl" });
  StableIds::Notes notes;
  auto forgot =
    Loaded(stored, StableIds(withoutSword, { "Sword.esp" }), &notes);
  REQUIRE(!forgot.owner.has_value());
  REQUIRE(forgot.inv.GetItemCount(Id(withoutSword, "f:Skyrim.esm")) == 7);
}

// Thornswood #9569: a form whose own keys name a forgotten plugin used to
// stop the whole server starting (FormDesc::ToFormId threw at load). Decode
// now answers for the form as a whole, and says each thing it did.
namespace {
const auto kWithoutTown = Order({ "Skyrim.esm", "Beards.esl" });
const auto kWithTown = Order({ "Skyrim.esm", "Town.esp", "Beards.esl" });

StableIds::Place Start()
{
  StableIds::Place p;
  p.cellOrWorld = "3c:Skyrim.esm";
  p.pos = { 100.f, 200.f, 300.f };
  p.angleZ = 72.f;
  return p;
}

MpChangeForm Placed(const char* form, const char* base, const char* cell)
{
  MpChangeForm f;
  f.recType = MpChangeForm::REFR;
  f.formDesc = FormDesc::FromString(form);
  f.baseDesc = FormDesc::FromString(base);
  f.worldOrCellDesc = FormDesc::FromString(cell);
  f.position = { 1.f, 2.f, 3.f };
  f.angle = { 0.f, 0.f, 9.f };
  return f;
}

MpChangeForm Person(const char* cell, const char* spawnCell)
{
  MpChangeForm f = Placed("ff000801", "7:Skyrim.esm", cell);
  f.recType = MpChangeForm::ACHR;
  f.profileId = 42;
  f.spawnPoint.cellOrWorldDesc = FormDesc::FromString(spawnCell);
  f.spawnPoint.pos = { 10.f, 20.f, 30.f };
  f.spawnPoint.rot = { 0.f, 0.f, 45.f };
  f.inv.AddItem(Id(kWithTown, "f:Skyrim.esm"), 5);
  return f;
}

StableIds::Form Answer(const MpChangeForm& f, const StableIds& ids,
                       StableIds::Notes& notes, nlohmann::json* out = nullptr)
{
  auto j = nlohmann::json::parse(Stored(f, StableIds(kWithTown, {})));
  auto answer = ids.Decode(j, notes);
  if (out) {
    *out = j;
  }
  return answer;
}
}

TEST_CASE("Stable ids: a forgotten plugin's own form is dropped whole and "
          "said",
          "[StableIds]")
{
  StableIds ids(kWithoutTown, { "Town.esp" }, Start());
  // A chest of the town's, holding gold somebody put in.
  auto chest = Placed("a1:Town.esp", "b1:Town.esp", "c1:Town.esp");
  chest.inv.AddItem(Id(kWithTown, "f:Skyrim.esm"), 120);
  StableIds::Notes notes;
  REQUIRE(Answer(chest, ids, notes) == StableIds::Form::Drop);
  REQUIRE(notes.size() == 1);
  REQUIRE_THAT(notes[0], ContainsSubstring("a1:Town.esp was dropped"));

  // An item the server made on the town's base, lying on a Skyrim road.
  auto made = Placed("ff000900", "d1:Town.esp", "3c:Skyrim.esm");
  notes.clear();
  REQUIRE(Answer(made, ids, notes) == StableIds::Form::Drop);
  REQUIRE_THAT(notes[0], ContainsSubstring("baseDesc is d1:Town.esp"));

  // An actor whose template is the town's.
  auto npc = Placed("30:Skyrim.esm", "30:Skyrim.esm", "3c:Skyrim.esm");
  npc.templateChain = { FormDesc::FromString("e1:Town.esp") };
  notes.clear();
  REQUIRE(Answer(npc, ids, notes) == StableIds::Form::Drop);
  REQUIRE_THAT(notes[0], ContainsSubstring("template e1:Town.esp"));
}

TEST_CASE("Stable ids: a form standing in a forgotten plugin's cell is "
          "dropped; one outside it is kept as it was",
          "[StableIds]")
{
  StableIds ids(kWithoutTown, { "Town.esp" }, Start());
  StableIds::Notes notes;
  REQUIRE(Answer(Placed("20:Skyrim.esm", "20:Skyrim.esm", "c1:Town.esp"), ids,
                 notes) == StableIds::Form::Drop);
  REQUIRE_THAT(notes[0], ContainsSubstring("stood in c1:Town.esp"));

  notes.clear();
  nlohmann::json j;
  REQUIRE(Answer(Placed("21:Skyrim.esm", "21:Skyrim.esm", "3c:Skyrim.esm"),
                 ids, notes, &j) == StableIds::Form::Keep);
  REQUIRE(notes.empty());
  REQUIRE(j["worldOrCellDesc"] == "3c:Skyrim.esm");
}

TEST_CASE("Stable ids: a character in a forgotten plugin's cell is put at "
          "their spawn point, with what they carry",
          "[StableIds]")
{
  StableIds ids(kWithoutTown, { "Town.esp" }, Start());
  StableIds::Notes notes;
  nlohmann::json j;
  REQUIRE(Answer(Person("c2:Town.esp", "3c:Skyrim.esm"), ids, notes, &j) ==
          StableIds::Form::Keep);
  REQUIRE(notes.size() == 1);
  REQUIRE_THAT(notes[0], ContainsSubstring("stood in c2:Town.esp"));

  simdjson::dom::parser parser;
  auto dump = j.dump();
  auto element = parser.parse(dump).value();
  auto f = MpChangeForm::JsonToChangeForm(element);
  REQUIRE(f.worldOrCellDesc.ToString() == "3c:Skyrim.esm");
  REQUIRE(f.position == NiPoint3(10.f, 20.f, 30.f));
  REQUIRE(f.angle == NiPoint3(0.f, 0.f, 45.f));
  REQUIRE(f.inv.GetItemCount(Id(kWithoutTown, "f:Skyrim.esm")) == 5);
  REQUIRE(f.profileId == 42);
}

TEST_CASE("Stable ids: a character whose spawn point is gone respawns at the "
          "server's start point, and stands there if their place is gone too",
          "[StableIds]")
{
  StableIds ids(kWithoutTown, { "Town.esp" }, Start());
  StableIds::Notes notes;
  nlohmann::json j;
  REQUIRE(Answer(Person("3c:Skyrim.esm", "c1:Town.esp"), ids, notes, &j) ==
          StableIds::Form::Keep);
  REQUIRE(j["spawnPoint_cellOrWorldDesc"] == "3c:Skyrim.esm");
  REQUIRE(j["spawnPoint_pos"][0] == 100.f);
  REQUIRE(j["worldOrCellDesc"] == "3c:Skyrim.esm");
  REQUIRE(j["position"][0] == 1.f); // where they stood is kept

  notes.clear();
  REQUIRE(Answer(Person("c2:Town.esp", "c1:Town.esp"), ids, notes, &j) ==
          StableIds::Form::Keep);
  REQUIRE(notes.size() == 2);
  REQUIRE(j["worldOrCellDesc"] == "3c:Skyrim.esm");
  REQUIRE(j["position"][2] == 300.f);
  REQUIRE(j["angle"][2] == 72.f);
}

TEST_CASE("Stable ids: a character whose every place is gone stops the load "
          "when the server names no start point",
          "[StableIds]")
{
  StableIds ids(kWithoutTown, { "Town.esp" });
  StableIds::Notes notes;
  REQUIRE_THROWS_WITH(Answer(Person("c2:Town.esp", "c1:Town.esp"), ids, notes),
                      ContainsSubstring("name no startPoints"));
}

TEST_CASE("Stable ids: a form of a plugin that is gone and not forgotten is "
          "left for the world to refuse",
          "[StableIds]")
{
  StableIds ids(kWithoutTown, {}, Start());
  StableIds::Notes notes;
  REQUIRE(Answer(Placed("a1:Town.esp", "b1:Town.esp", "c1:Town.esp"), ids,
                 notes) == StableIds::Form::Keep);
  REQUIRE(notes.empty());
}
