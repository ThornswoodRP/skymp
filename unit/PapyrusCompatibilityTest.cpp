#include "TestUtils.hpp"
#include <catch2/catch_all.hpp>

// PartOne_ActivateTest.cpp
extern espm::CompressedFieldsCache g_dummyCache;
PartOne& GetPartOne();

TEST_CASE("Should be able to harvest a Nirnroot", "[Papyrus][espm]")
{
  auto& partOne = GetPartOne();

  auto& nirnrootRef = partOne.worldState.GetFormAt<MpObjectReference>(0xa4de9);

  partOne.worldState.AddForm(
    std::make_unique<MpActor>(LocationalData{ nirnrootRef.GetPos(), NiPoint3(),
                                              nirnrootRef.GetCellOrWorld() },
                              FormCallbacks::DoNothing()),
    0xff000000);
  auto& actor = partOne.worldState.GetFormAt<MpActor>(0xff000000);

  enum
  {
    NirnrootIngr = 0x59b86
  };
  // THORNSWOOD (Thornswood #5035). This nirnroot stands outdoors, in a
  // worldspace, where the server used to drop every game script but Sweet*
  // ones. Its own script is what hands the nirnroot over below.
  auto worldId =
    nirnrootRef.GetCellOrWorld().ToFormId(partOne.worldState.espmFiles);
  auto world = partOne.worldState.GetEspm().GetBrowser().LookupById(worldId);
  REQUIRE(world.rec);
  REQUIRE(world.rec->GetType() == "WRLD");

  REQUIRE(actor.GetInventory().GetItemCount(NirnrootIngr) == 0);
  nirnrootRef.Activate(actor);
  REQUIRE(nirnrootRef.HasScript("NirnrootACTIVATORScript"));
  REQUIRE(actor.GetInventory().GetItemCount(NirnrootIngr) == 1);
  nirnrootRef.Activate(actor);
  REQUIRE(actor.GetInventory().GetItemCount(NirnrootIngr) == 1);

  partOne.worldState.DestroyForm(0xff000000);
}

TEST_CASE("Server crash in CallMethod", "[Papyrus][espm]")
{
  auto& partOne = GetPartOne();

  auto& ref = partOne.worldState.GetFormAt<MpObjectReference>(0xd8995);
  partOne.worldState.AddForm(
    std::make_unique<MpActor>(
      LocationalData{ ref.GetPos(), NiPoint3(), ref.GetCellOrWorld() },
      FormCallbacks::DoNothing()),
    0xff000000);
  auto& actor = partOne.worldState.GetFormAt<MpActor>(0xff000000);

  // The plugin locks it, and a shut lock refuses the press before any script
  // hears of it, an NPC's too (Thornswood #10717).
  REQUIRE(ref.IsLocked());
  ref.SetLocked(false);
  ref.Activate(actor);
  partOne.worldState.DestroyForm(0xff000000);

  REQUIRE(ref.HasScript("dunFortSnowhawkActivateIfUnlocked"));
  ref.SetLocked(true);
}

TEST_CASE("Server crash in PropGet", "[Papyrus][espm]")
{
  auto& partOne = GetPartOne();

  auto& ref = partOne.worldState.GetFormAt<MpObjectReference>(0xabb6f);
  partOne.worldState.AddForm(
    std::make_unique<MpActor>(
      LocationalData{ ref.GetPos(), NiPoint3(), ref.GetCellOrWorld() },
      FormCallbacks::DoNothing()),
    0xff000000);
  auto& actor = partOne.worldState.GetFormAt<MpActor>(0xff000000);

  ref.Activate(actor);
  partOne.worldState.DestroyForm(0xff000000);

  REQUIRE(ref.HasScript("defaultDisableHavokOnLoad"));
}

// https://github.com/skyrim-multiplayer/issue-tracker/issues/11
TEST_CASE("Activate auto load door in BrokenOarGrotto01", "[PartOne][espm]")
{
  auto& partOne = GetPartOne();

  auto& ref = partOne.worldState.GetFormAt<MpObjectReference>(87048);

  partOne.worldState.AddForm(
    std::make_unique<MpActor>(
      LocationalData{ ref.GetPos(), NiPoint3(), ref.GetCellOrWorld() },
      FormCallbacks::DoNothing()),
    0xff000000);
  auto& actor = partOne.worldState.GetFormAt<MpActor>(0xff000000);

  ref.Activate(actor);

  REQUIRE(actor.GetCellOrWorld() == FormDesc::Tamriel());

  partOne.worldState.DestroyForm(0xff000000);

  REQUIRE(ref.HasScript("DefaultNoEnemiesFollowDoorScript"));
}

TEST_CASE("OnTriggerEnter crash in MovarthsLairExterior01", "[PartOne][espm]")
{
  auto& partOne = GetPartOne();

  auto& ref = partOne.worldState.GetFormAt<MpObjectReference>(464472);

  partOne.worldState.AddForm(
    std::make_unique<MpActor>(
      LocationalData{ { 0, 0, 0 }, NiPoint3(), ref.GetCellOrWorld() },
      FormCallbacks::DoNothing()),
    0xff000000);
  auto& actor = partOne.worldState.GetFormAt<MpActor>(0xff000000);

  actor.SetPos(ref.GetPos());
  partOne.worldState.Tick();

  partOne.worldState.DestroyForm(0xff000000);

  REQUIRE(ref.HasScript("ms14ghoruunentrance"));
}

// THORNSWOOD (Thornswood #8379). A reference with scripts gives its object
// to the script machine; the machine lets go of it when the reference is
// destroyed.
TEST_CASE("A destroyed reference's script object is freed",
          "[Papyrus][espm][RemoveObject]")
{
  auto& partOne = GetPartOne();

  auto& nirnrootRef = partOne.worldState.GetFormAt<MpObjectReference>(0xa4de9);
  constexpr uint32_t kRefId = 0xff000001;
  partOne.worldState.AddForm(
    std::make_unique<MpObjectReference>(
      LocationalData{ nirnrootRef.GetPos(), NiPoint3(),
                      nirnrootRef.GetCellOrWorld() },
      FormCallbacks::DoNothing(), nirnrootRef.GetBaseId(), "ACTI"),
    kRefId);
  auto& ref = partOne.worldState.GetFormAt<MpObjectReference>(kRefId);

  // Any event starts the reference's scripts.
  ref.SendPapyrusEvent("OnThornswoodNothing");
  REQUIRE(ref.HasScript("NirnrootACTIVATORScript"));

  std::weak_ptr<IGameObject> watch = ref.ToGameObject();
  VarValue value = ref.ToVarValue();
  partOne.worldState.DestroyForm(kRefId);

  REQUIRE(watch.expired());
  REQUIRE(value == VarValue::None());
}
