#include "WorldState.h"
#include "Appearance.h"
#include "FormCallbacks.h"
#include "MpActor.h"
#include "MpForm.h"
#include "MpChangeForms.h"
#include "MsgType.h"
#include "PartOne.h"
#include "libespm/LoadOrder.h"
#include <algorithm>
#include <catch2/catch_all.hpp>
#include <nlohmann/json.hpp>

using Catch::Matchers::ContainsSubstring;

extern espm::Loader& GetEspmLoader();

TEST_CASE("Staged furniture stays disabled through a save and reload",
          "[WorldState]")
{
  constexpr auto marker = "12345678-1234-1234-1234-123456789abc";
  constexpr uint32_t stool = 0x74ec6;
  constexpr uint32_t tamriel = 0x3c;
  PartOne first;
  first.AttachEspm(&GetEspmLoader());
  auto object = std::make_unique<MpObjectReference>(
    LocationalData{ { 0, 0, 0 }, { 0, 0, 0 }, FormDesc::Tamriel() },
    first.CreateFormCallbacks(), stool, "FURN");
  object->PrepareFurniturePlacement(marker);
  const auto id = first.worldState.GenerateFormId();
  first.worldState.AddForm(std::move(object), id);
  auto& created = first.worldState.GetFormAt<MpObjectReference>(id);
  REQUIRE(first.worldState.FindFurniturePlacement(stool, marker) == id);
  REQUIRE(created.IsDisabled());
  REQUIRE_THROWS(created.PrepareFurniturePlacement(marker));
  created.ForceSubscriptionsUpdate();
  REQUIRE(first.worldState.GetGrids().count(tamriel) == 0);

  simdjson::dom::parser parser;
  const auto serialized = MpChangeForm::ToJson(created.GetChangeForm()).dump();
  auto json = parser.parse(serialized).value();
  const auto saved = MpChangeForm::JsonToChangeForm(json);
  REQUIRE(saved.isDisabled);
  REQUIRE(saved.dynamicFields.GetValueDump(
            MpObjectReference::kFurniturePlacementMarker) ==
          nlohmann::json(marker).dump());

  PartOne recovered;
  recovered.AttachEspm(&GetEspmLoader());
  recovered.worldState.LoadChangeForm(saved, recovered.CreateFormCallbacks());
  auto& staged = recovered.worldState.GetFormAt<MpObjectReference>(id);
  REQUIRE(recovered.worldState.FindFurniturePlacement(stool, marker) == id);
  REQUIRE(staged.IsDisabled());
  REQUIRE(staged.GetDynamicFields().GetValueDump(
            MpObjectReference::kFurniturePlacementMarker) ==
          nlohmann::json(marker).dump());
  staged.SetPos({ 10, 20, 30 });
  REQUIRE(recovered.worldState.GetGrids().count(tamriel) == 0);
  staged.Enable();
  REQUIRE_FALSE(staged.IsDisabled());
  REQUIRE(recovered.worldState.GetGrids().count(tamriel) == 1);
}

TEST_CASE("Designer UUID index resolves only live current dynamic objects", "[WorldState][CellDesign]")
{
  const auto uuid = nlohmann::json("12345678-1234-1234-1234-123456789abc").dump();
  constexpr auto key = "private.indexed.cellDesignObjectUuid";
  constexpr auto retired = "private.cellDesignRetiredUuid";
  constexpr uint32_t base = 0xe87; // measured STAT in Skyrim.esm
  PartOne server;
  server.AttachEspm(&GetEspmLoader());
  auto& world = server.worldState;
  auto add = [&](uint32_t id) -> MpObjectReference& {
    world.AddForm(std::make_unique<MpObjectReference>(
      LocationalData{ { 10, 20, 30 }, {}, FormDesc::Tamriel() },
      server.CreateFormCallbacks(), base, "STAT"), id);
    auto& ref = world.GetFormAt<MpObjectReference>(id);
    ref.RegisterPrivateIndexedProperty(key, uuid);
    return ref;
  };
  auto& current = add(0xff000100);
  auto& duplicate = add(0xff000101);
  auto& deleted = add(0xff000102);
  auto& retiring = add(0xff000103);
  deleted.Delete();
  retiring.SetPropertyValueDump(retired, uuid, false, false);
  const auto mapKey = world.MakePrivateIndexedPropertyMapKey(key, uuid);
  // A stale id can remain in the legacy index after an object is destroyed.
  world.actorIdByPrivateIndexedProperty[mapKey].insert(0xff000104);
  const auto actorId = server.CreateActor(0xff000105, { 10, 20, 30 }, 0, 0x3c);
  world.GetFormAt<MpActor>(actorId).RegisterPrivateIndexedProperty(key, uuid);
  CHECK(world.FindCellDesignObjects(uuid) == (std::vector<uint32_t>{ 0xff000100, 0xff000101 }));
  duplicate.RegisterPrivateIndexedProperty(key, "null");
  world.actorIdByPrivateIndexedProperty[mapKey].insert(duplicate.GetFormId());
  CHECK(world.FindCellDesignObjects(uuid) == std::vector<uint32_t>{ 0xff000100 });
  CHECK(world.FindCellDesignObjects("null").empty());
  CHECK(world.FindCellDesignObjects("{}").empty());

  simdjson::dom::parser parser;
  const auto serialized = MpChangeForm::ToJson(current.GetChangeForm()).dump();
  auto json = parser.parse(serialized).value();
  const auto saved = MpChangeForm::JsonToChangeForm(json);
  PartOne recovered;
  recovered.AttachEspm(&GetEspmLoader());
  recovered.worldState.LoadChangeForm(saved, recovered.CreateFormCallbacks());
  CHECK(recovered.worldState.FindCellDesignObjects(uuid) == std::vector<uint32_t>{ 0xff000100 });
}

TEST_CASE("Staged ferry deck identity survives persistence", "[FerryDeck]")
{
  constexpr auto marker = "12345678-1234-1234-1234-123456789abc";
  constexpr uint32_t base = 0xe87; // measured STAT in Skyrim.esm
  PartOne first;
  first.AttachEspm(&GetEspmLoader());
  auto object = std::make_unique<MpObjectReference>(
    LocationalData{ { 100, 200, 30 }, { 0, 0, 90 }, FormDesc::Tamriel() },
    first.CreateFormCallbacks(), base, "STAT");
  object->PrepareFerryDeck(marker);
  const auto id = first.worldState.GenerateFormId();
  first.worldState.AddForm(std::move(object), id);
  auto& created = first.worldState.GetFormAt<MpObjectReference>(id);
  REQUIRE(created.IsDisabled());
  REQUIRE_THROWS(created.PrepareFerryDeck(marker));
  simdjson::dom::parser parser;
  const auto serialized = MpChangeForm::ToJson(created.GetChangeForm()).dump();
  auto json = parser.parse(serialized).value();
  const auto saved = MpChangeForm::JsonToChangeForm(json);
  PartOne recovered;
  recovered.AttachEspm(&GetEspmLoader());
  recovered.worldState.LoadChangeForm(saved, recovered.CreateFormCallbacks());
  const auto& staged = recovered.worldState.GetFormAt<MpObjectReference>(id);
  REQUIRE(recovered.worldState.FindFerryDeck(base, marker) == id);
  REQUIRE(staged.IsDisabled());
  CHECK(staged.IsFerryDeck(marker));
  CHECK(staged.GetPos() == NiPoint3(100, 200, 30));
  CHECK(staged.GetAngle() == NiPoint3(0, 0, 90));
  recovered.worldState.CleanupFerryDecks("12345678-1234-1234-1234-123456789a");
  CHECK(recovered.worldState.FindFerryDeck(base, marker) == 0);

  constexpr auto otherMarker = "92345678-1234-1234-1234-123456789abc";
  auto otherSaved = saved;
  otherSaved.formDesc = FormDesc::FromFormId(0xff008001, recovered.worldState.espmFiles);
  otherSaved.isDisabled = false;
  otherSaved.dynamicFields.SetValueDump(MpObjectReference::kFerryDeckMarker,
    nlohmann::json(otherMarker).dump());
  recovered.worldState.LoadChangeForm(otherSaved, recovered.CreateFormCallbacks());
  auto unmarked = otherSaved;
  unmarked.formDesc = FormDesc::FromFormId(0xff008002, recovered.worldState.espmFiles);
  unmarked.dynamicFields.SetValueDump(MpObjectReference::kFerryDeckMarker, "null");
  recovered.worldState.LoadChangeForm(unmarked, recovered.CreateFormCallbacks());
  auto& staticFurniture = recovered.worldState.GetFormAt<MpObjectReference>(0xff008002);
  CHECK(recovered.worldState.FindFerryDeck(base, otherMarker) == 0xff008001);
  recovered.worldState.CleanupFerryDecks("");
  CHECK(recovered.worldState.FindFerryDeck(base, otherMarker) == 0);
  CHECK_FALSE(staticFurniture.IsDeleted());
  CHECK_FALSE(staticFurniture.IsDisabled());
}

TEST_CASE("AddForm failures", "[WorldState]")
{
  WorldState worldState;
  worldState.AddForm(std::unique_ptr<MpForm>(new MpForm), 0xff000000);
  REQUIRE_THROWS_WITH(
    worldState.AddForm(std::unique_ptr<MpForm>(new MpForm), 0xff000000),
    ContainsSubstring("Form with id ff000000 already exists"));
}

TEST_CASE("DestroyForm failures", "[WorldState]")
{
  WorldState worldState;
  REQUIRE_THROWS_WITH(
    worldState.DestroyForm(0x12345678),
    ContainsSubstring("Form with id 12345678 doesn't exist"));

  worldState.AddForm(std::unique_ptr<MpForm>(new MpForm), 0x12345678);
  REQUIRE_THROWS_WITH(
    worldState.DestroyForm<MpActor>(0x12345678),
    ContainsSubstring("Expected form 12345678 to be Actor, but got Form"));
}

TEST_CASE("Load ChangeForm of created Actor", "[WorldState]")
{
  WorldState worldState;
  worldState.espmFiles =
    espm::LoadOrder::FullPlugins({ "Morrowind.esm", "Tribunal.esm" });

  MpChangeForm changeForm;
  changeForm.recType = MpChangeForm::ACHR;
  changeForm.position = { 1, 2, 3 };
  changeForm.worldOrCellDesc = FormDesc::Tamriel();
  changeForm.baseDesc = { 0xabcd, "Tribunal.esm" };

  worldState.LoadChangeForm(changeForm, FormCallbacks::DoNothing());

  auto& refr = worldState.GetFormAt<MpActor>(0xff000000);
  REQUIRE(refr.GetFormId() == 0xff000000);
  REQUIRE(refr.GetChangeForm().formDesc.ToString() == "0");
  REQUIRE(refr.GetPos() == NiPoint3{ 1, 2, 3 });
  REQUIRE(refr.GetCellOrWorld() == FormDesc::Tamriel());
  REQUIRE(refr.GetBaseId() == 0x0100abcd);
}

TEST_CASE("Load ChangeForm of created Actor with isDisabled=true",
          "[WorldState]")
{
  WorldState worldState;
  worldState.espmFiles =
    espm::LoadOrder::FullPlugins({ "Morrowind.esm", "Tribunal.esm" });

  MpChangeForm changeForm;
  changeForm.recType = MpChangeForm::ACHR;
  changeForm.worldOrCellDesc = FormDesc::FromString("dead:Morrowind.esm");
  changeForm.baseDesc = { 0xabcd, "Tribunal.esm" };
  changeForm.isDisabled = true;

  worldState.LoadChangeForm(changeForm, FormCallbacks::DoNothing());

  auto& refr = worldState.GetFormAt<MpActor>(0xff000000);
  REQUIRE(refr.IsDisabled());

  // Disabled actors should not pollute grids during load process
  REQUIRE(worldState.GetGrids().count(0xdead) == 0);
}

TEST_CASE("Load ChangeForm of created Actor with profileId", "[WorldState]")
{
  WorldState worldState;
  worldState.espmFiles =
    espm::LoadOrder::FullPlugins({ "Morrowind.esm", "Tribunal.esm" });

  MpChangeForm changeForm;
  changeForm.recType = MpChangeForm::ACHR;
  changeForm.worldOrCellDesc = FormDesc::FromString("dead:Morrowind.esm");
  changeForm.baseDesc = { 0xabcd, "Tribunal.esm" };
  changeForm.isDisabled = true;
  changeForm.profileId = 100;

  REQUIRE(worldState.GetActorsByProfileId(100).empty());
  worldState.LoadChangeForm(changeForm, FormCallbacks::DoNothing());

  REQUIRE(worldState.GetGrids().count(0xdead) == 0);
  REQUIRE(worldState.GetActorsByProfileId(100) ==
          std::set<uint32_t>({ 0xff000000 }));
}

TEST_CASE("Load ChangeForm of modified object", "[WorldState]")
{
  WorldState worldState;
  worldState.espmFiles = espm::LoadOrder::FullPlugins({ "Skyrim.esm" });

  MpChangeForm changeForm;
  changeForm.formDesc = { 0xeeee, "Skyrim.esm" };
  changeForm.position = { 1, 2, 3 };
  changeForm.worldOrCellDesc = FormDesc::Tamriel();
  changeForm.baseDesc = { 0xabcd, "Skyrim.esm" };

  auto newRefr = new MpObjectReference(
    LocationalData(), FormCallbacks::DoNothing(), 0x0000abcd, "STAT");
  worldState.AddForm(std::unique_ptr<MpObjectReference>(newRefr), 0xeeee);

  worldState.LoadChangeForm(changeForm, FormCallbacks::DoNothing());
  auto& refr = worldState.GetFormAt<MpObjectReference>(0xeeee);
  REQUIRE(refr.GetFormId() == 0xeeee);
  REQUIRE(refr.GetChangeForm().formDesc.ToString() == "eeee:Skyrim.esm");
  REQUIRE(refr.GetPos() == NiPoint3{ 1, 2, 3 });
  REQUIRE(refr.GetCellOrWorld() == FormDesc::Tamriel());
  REQUIRE(refr.GetBaseId() == 0x0000abcd);
  REQUIRE(refr.Type() == std::string("ObjectReference"));
  REQUIRE(&refr == newRefr);
}

TEST_CASE("Load ChangeForm of modified object with changed baseType",
          "[WorldState]")
{
  WorldState worldState;
  worldState.espmFiles = espm::LoadOrder::FullPlugins({ "Skyrim.esm" });
  auto newRefr = new MpObjectReference(
    LocationalData(), FormCallbacks::DoNothing(), 0x0000ded0, "STAT");
  worldState.AddForm(std::unique_ptr<MpObjectReference>(newRefr), 0xeeee);

  MpChangeForm changeForm;
  changeForm.formDesc = { 0xeeee, "Skyrim.esm" };
  changeForm.baseDesc = { 0xabcd, "Skyrim.esm" };

  worldState.LoadChangeForm(changeForm, FormCallbacks::DoNothing());

  // Currently, baseId is not changed. I'm not sure if it should be changed.
  REQUIRE(newRefr->GetBaseId() == 0x0000ded0);

  // REQUIRE_THROWS_WITH(
  //   worldState.LoadChangeForm(changeForm, FormCallbacks::DoNothing()),
  //   ContainsSubstring("Anomally, baseId should never change (ded0 =>
  //   abcd)"));
}

extern PartOne& GetPartOne();

TEST_CASE("Loads VirtualMachine with all scripts", "[WorldState]")
{
  auto& p = GetPartOne();
  p.worldState.GetPapyrusVm();
}

// Thornswood #5035: without its natives each call of Math's logged "Function
// not found" and gave the script None.
TEST_CASE("The world's script machine has Math's natives", "[WorldState]")
{
  auto& vm = GetPartOne().worldState.GetPapyrusVm();
  std::vector<VarValue> arguments{ VarValue(-2.5) };
  auto result = vm.CallStatic("Math", "Abs", arguments);
  REQUIRE(result.GetType() == VarValue::kType_Float);
  REQUIRE(static_cast<double>(result) == 2.5);
}

TEST_CASE("HasEspmFile is working correctly", "[WorldState]")
{
  WorldState worldState;
  worldState.espmFiles = espm::LoadOrder::FullPlugins({ "file1", "file2" });
  REQUIRE(worldState.HasEspmFile("file1"));
  REQUIRE(worldState.HasEspmFile("file2"));
  REQUIRE_FALSE(worldState.HasEspmFile("BlowSkyrimModIndustry.exe"));
}

espm::Loader& GetEspmLoader();

namespace {
// A saved character whose appearance names a race the load order does not
// have as a RACE record. 0x7 is the player's NPC_ record, so it resolves to a
// record that is not a race, which is what LoadChangeForm refuses.
MpChangeForm CharacterWithUnreadableRace(WorldState& worldState,
                                         uint32_t formId, int32_t profileId)
{
  Appearance appearance;
  appearance.raceId = 0x7;
  MpChangeForm changeForm;
  changeForm.recType = MpChangeForm::ACHR;
  changeForm.formDesc = FormDesc::FromFormId(formId, worldState.espmFiles);
  changeForm.baseDesc = FormDesc::FromFormId(0x7, worldState.espmFiles);
  changeForm.worldOrCellDesc = FormDesc::FromString("3c:Skyrim.esm");
  changeForm.profileId = profileId;
  changeForm.appearanceDump = appearance.ToJson();
  return changeForm;
}
}

TEST_CASE("A saved character whose race cannot be read keeps its id",
          "[WorldState][espm]")
{
  // Thornswood #1269. The dev server skipped ff000005, ff00000a and ff00000d
  // at every start ("bad raceId in appearanceDump"), GenerateFormId saw their
  // ids as free, and the next two new characters were made as ff00000a and
  // ff00000d, which saved over the records on disk.
  WorldState worldState;
  worldState.AttachEspm(&GetEspmLoader(),
                        [] { return FormCallbacks::DoNothing(); });

  worldState.LoadChangeForm(
    CharacterWithUnreadableRace(worldState, 0xff000000, 964481319),
    FormCallbacks::DoNothing());
  worldState.LoadChangeForm(
    CharacterWithUnreadableRace(worldState, 0xff000002, -1),
    FormCallbacks::DoNothing());

  // not loaded, and not counted as the profile's character
  REQUIRE_FALSE(worldState.LookupFormById(0xff000000));
  REQUIRE_FALSE(worldState.LookupFormById(0xff000002));
  REQUIRE(worldState.GetActorsByProfileId(964481319).empty());

  // kept aside, with the profile it belongs to
  REQUIRE(worldState.GetUnreadableChangeForms() ==
          std::map<uint32_t, int32_t>{ { 0xff000000, 964481319 },
                                       { 0xff000002, -1 } });

  // and by profile, which is what the gamemode asks when it makes that
  // profile a new character
  REQUIRE(worldState.GetUnreadableChangeFormsOfProfile(964481319) ==
          std::vector<uint32_t>{ 0xff000000 });
  REQUIRE(worldState.GetUnreadableChangeFormsOfProfile(-1) ==
          std::vector<uint32_t>{ 0xff000002 });
  REQUIRE(worldState.GetUnreadableChangeFormsOfProfile(77).empty());

  // and neither id is handed to a new form, so nothing is saved over them
  REQUIRE(worldState.GenerateFormId() == 0xff000001);
  REQUIRE(worldState.GenerateFormId() == 0xff000003);
  REQUIRE(worldState.GenerateFormId() == 0xff000004);
}

TEST_CASE("A saved character whose race can be read still loads",
          "[WorldState][espm]")
{
  WorldState worldState;
  worldState.AttachEspm(&GetEspmLoader(),
                        [] { return FormCallbacks::DoNothing(); });

  auto changeForm = CharacterWithUnreadableRace(worldState, 0xff000000, 77);
  Appearance appearance;
  appearance.raceId = 0x13746; // NordRace, Skyrim.esm
  changeForm.appearanceDump = appearance.ToJson();
  worldState.LoadChangeForm(changeForm, FormCallbacks::DoNothing());

  REQUIRE(worldState.LookupFormById(0xff000000));
  REQUIRE(worldState.GetActorsByProfileId(77) ==
          std::set<uint32_t>({ 0xff000000 }));
  REQUIRE(worldState.GetUnreadableChangeForms().empty());
  REQUIRE(worldState.GetUnreadableChangeFormsOfProfile(77).empty());
  REQUIRE(worldState.GenerateFormId() == 0xff000001);
}

namespace {
// An actor whose Init throws, standing in for any form that fails to
// initialize after AddForm has given it an index (Thornswood #1277).
class ActorThatFailsInit : public MpActor
{
public:
  using MpActor::MpActor;
  void Init(WorldState*, uint32_t, bool) override
  {
    throw std::runtime_error("init failed on purpose");
  }
};

std::unique_ptr<MpForm> MakeUnownedActor()
{
  return std::make_unique<MpActor>(LocationalData(),
                                   FormCallbacks::DoNothing());
}
}

TEST_CASE("LookupFormByIdx returns null for a destroyed actor and the new "
          "actor when its index is reused (Thornswood #1277)",
          "[WorldState]")
{
  WorldState worldState;

  worldState.AddForm(MakeUnownedActor(), 0xff000001);
  auto& first = worldState.GetFormAt<MpActor>(0xff000001);
  const int idx = static_cast<int>(first.GetIdx());
  REQUIRE(worldState.LookupFormByIdx(idx) == &first);

  worldState.DestroyForm<MpActor>(0xff000001);
  REQUIRE(worldState.LookupFormByIdx(idx) == nullptr);

  worldState.AddForm(MakeUnownedActor(), 0xff000002);
  auto& second = worldState.GetFormAt<MpActor>(0xff000002);
  REQUIRE(static_cast<int>(second.GetIdx()) == idx);
  REQUIRE(worldState.LookupFormByIdx(idx) == &second);
}

TEST_CASE("A form whose Init fails leaves no index and no lookup entry "
          "behind (Thornswood #1277)",
          "[WorldState]")
{
  WorldState worldState;

  worldState.AddForm(MakeUnownedActor(), 0xff000001);
  const int firstIdx =
    static_cast<int>(worldState.GetFormAt<MpActor>(0xff000001).GetIdx());
  const int failedIdx = firstIdx + 1;

  REQUIRE_THROWS_WITH(
    worldState.AddForm(std::make_unique<ActorThatFailsInit>(
                         LocationalData(), FormCallbacks::DoNothing()),
                       0xff000002),
    ContainsSubstring("init failed on purpose"));
  REQUIRE(worldState.LookupFormByIdx(failedIdx) == nullptr);

  // The failed form's index was given back, so the next form takes it.
  worldState.AddForm(MakeUnownedActor(), 0xff000003);
  auto& next = worldState.GetFormAt<MpActor>(0xff000003);
  REQUIRE(static_cast<int>(next.GetIdx()) == failedIdx);
  REQUIRE(worldState.LookupFormByIdx(failedIdx) == &next);
}

TEST_CASE("GetAllForms lists forms made and leaves out forms destroyed after "
          "its first call",
          "[WorldState][GetAllForms]")
{
  // Thornswood #8316: the first answer for a plugin was kept for the whole
  // run, so a form made later was never listed and a destroyed one stayed.
  using espm::PluginSlot;
  WorldState worldState;
  worldState.espmFiles = espm::LoadOrder(
    { "Skyrim.esm", "Beards.esp" },
    { PluginSlot{ false, 0 }, PluginSlot{ true, 0 } });
  const auto add = [&](uint32_t id) {
    worldState.AddForm(std::make_unique<MpObjectReference>(
                         LocationalData(), FormCallbacks::DoNothing(),
                         0x00000d62, "STAT"),
                       id);
  };
  const auto sorted = [](const std::shared_ptr<std::vector<uint32_t>>& ids) {
    REQUIRE(ids);
    auto res = *ids;
    std::sort(res.begin(), res.end());
    return res;
  };

  add(0xFF000001);
  add(0xFE000801);
  add(0x00000d62);
  const auto createdFirst = worldState.GetAllForms(0xFF);
  const auto beardsFirst = worldState.GetAllForms(0x100);
  const auto skyrimFirst = worldState.GetAllForms(0);
  REQUIRE(sorted(createdFirst) == std::vector<uint32_t>{ 0xFF000001 });
  REQUIRE(sorted(beardsFirst) == std::vector<uint32_t>{ 0xFE000801 });
  REQUIRE(sorted(skyrimFirst) == std::vector<uint32_t>{ 0x00000d62 });

  // A form made after the first call is in the second
  const auto made = worldState.GenerateFormId();
  add(made);
  add(0xFE000802);
  REQUIRE_THAT(*worldState.GetAllForms(0xFF),
               Catch::Matchers::UnorderedEquals(
                 std::vector<uint32_t>{ 0xFF000001, made }));
  REQUIRE(sorted(worldState.GetAllForms(0x100)) ==
          std::vector<uint32_t>{ 0xFE000801, 0xFE000802 });
  // Another plugin's list is not changed by it
  REQUIRE(worldState.GetAllForms(0) == skyrimFirst);

  // A saved ChangeForm waiting for its record is listed once it arrives
  MpChangeForm deferred;
  deferred.recType = MpChangeForm::REFR;
  deferred.formDesc = FormDesc(0x00000d63, "Skyrim.esm");
  deferred.baseDesc = FormDesc(0x00000d62, "Skyrim.esm");
  worldState.LoadChangeForm(deferred, FormCallbacks::DoNothing());
  REQUIRE(sorted(worldState.GetAllForms(0)) ==
          std::vector<uint32_t>{ 0x00000d62, 0x00000d63 });

  // A destroyed form is gone from the next call
  worldState.DestroyForm(0xFF000001);
  worldState.DestroyForm(0xFE000801);
  REQUIRE(sorted(worldState.GetAllForms(0xFF)) ==
          std::vector<uint32_t>{ made });
  REQUIRE(sorted(worldState.GetAllForms(0x100)) ==
          std::vector<uint32_t>{ 0xFE000802 });

  // A list already handed out is never edited afterwards: the addon gives
  // the gamemode a view of it, not a copy
  REQUIRE(sorted(createdFirst) == std::vector<uint32_t>{ 0xFF000001 });
  REQUIRE(sorted(beardsFirst) == std::vector<uint32_t>{ 0xFE000801 });

  // Nothing changed since the last call: the same list comes back
  const auto again = worldState.GetAllForms(0xFF);
  REQUIRE(worldState.GetAllForms(0xFF) == again);
}
