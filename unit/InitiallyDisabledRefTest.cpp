#include "FormCallbacks.h"
#include "MpChangeForms.h"
#include "MpForm.h"
#include "MpObjectReference.h"
#include "TestUtils.hpp"
#include "WorldState.h"
#include "script_classes/PapyrusObjectReference.h"
#include "script_objects/MpFormGameObject.h"
#include <algorithm>
#include <catch2/catch_all.hpp>
#include <libespm/Loader.h>

espm::Loader& GetEspmLoader();
PartOne& GetPartOne();

// Thornswood #8917. The server never made a reference placed initially
// disabled, so a script on the server that enables one found no object and
// nobody saw it come on. Bleak Falls Barrow's oil pool (0x9b0e0, TrapOilPool)
// links to the torch light 0xb8717, placed initially disabled, and enables it
// as the pool burns. Both are in Bleak Falls Barrow (0x371de), at cell 1, -2.
namespace {
constexpr uint32_t kBleakFallsBarrow = 0x371de;
constexpr uint32_t kOilPool = 0x9b0e0;
constexpr uint32_t kOilPoolLight = 0xb8717;
constexpr int16_t kCellX = 1;
constexpr int16_t kCellY = -2;

void AttachPlugins(WorldState& world)
{
  world.AttachEspm(&GetEspmLoader(),
                   [] { return FormCallbacks::DoNothing(); });
}

bool Lists(WorldState& world, uint32_t formId)
{
  const auto all = world.GetAllForms(formId >> 24);
  return all && std::find(all->begin(), all->end(), formId) != all->end();
}
}

TEST_CASE("A reference placed initially disabled is made, disabled, when "
          "asked for by id",
          "[InitiallyDisabled][WorldState][espm]")
{
  const auto lookup = GetEspmLoader().GetBrowser().LookupById(kOilPoolLight);
  REQUIRE(lookup.rec);
  REQUIRE((lookup.rec->GetFlags() & 0x800) != 0);

  WorldState world;
  AttachPlugins(world);
  const auto form = world.LookupFormById(kOilPoolLight);
  REQUIRE(form);
  const auto refr = form->AsObjectReference();
  REQUIRE(refr);
  REQUIRE_FALSE(refr->AsActor());
  REQUIRE(refr->GetBaseType() == "LIGH");
  REQUIRE(refr->IsDisabled());

  // A script's Enable switches it on, and that change is saved.
  refr->Enable();
  REQUIRE_FALSE(refr->IsDisabled());
  REQUIRE_FALSE(refr->GetChangeForm().isDisabled);
}

TEST_CASE("The oil pool's script finds its light and switches it on",
          "[InitiallyDisabled][Papyrus][espm]")
{
  PartOne& p = GetPartOne();
  const auto pool = p.worldState.LookupFormById(kOilPool);
  REQUIRE(pool);
  REQUIRE(pool->AsObjectReference());
  PapyrusObjectReference papyrus;

  // TrapOilPool's GetLinkedRef: the light, held disabled.
  const auto linked =
    papyrus.GetLinkedRef(pool->AsObjectReference()->ToVarValue(), {});
  const auto light = GetFormPtr<MpObjectReference>(linked);
  REQUIRE(light);
  REQUIRE(light->GetFormId() == kOilPoolLight);
  REQUIRE(light->IsDisabled());

  // Its Enable, as the pool burns.
  papyrus.Enable(linked, {});
  REQUIRE_FALSE(light->IsDisabled());
}

TEST_CASE("Cells streaming in still leave out references placed initially "
          "disabled, until one is asked for by id",
          "[InitiallyDisabled][WorldState][espm]")
{
  WorldState world;
  AttachPlugins(world);
  world.GetNeighborsByPosition(kBleakFallsBarrow, kCellX, kCellY);

  // The cell came in: the pool beside the light is there.
  REQUIRE(world.LookupFormByIdNoLoad(kOilPool));
  REQUIRE_FALSE(world.LookupFormByIdNoLoad(kOilPoolLight));
  REQUIRE_FALSE(Lists(world, kOilPoolLight));

  // Asked for by id after the stream left it out, it is made and listed.
  const auto form = world.LookupFormById(kOilPoolLight);
  REQUIRE(form);
  REQUIRE(form->AsObjectReference()->IsDisabled());
  REQUIRE(Lists(world, kOilPoolLight));
}

TEST_CASE("A reference placed initially disabled that a script enabled is "
          "made, enabled, after a restart",
          "[InitiallyDisabled][WorldState][espm]")
{
  MpChangeForm saved;
  {
    WorldState world;
    AttachPlugins(world);
    const auto form = world.LookupFormById(kOilPoolLight);
    REQUIRE(form);
    form->AsObjectReference()->Enable();
    saved = form->AsObjectReference()->GetChangeForm();
  }
  REQUIRE_FALSE(saved.isDisabled);

  WorldState restarted;
  AttachPlugins(restarted);
  restarted.LoadChangeForm(saved, FormCallbacks::DoNothing());
  REQUIRE_FALSE(restarted.LookupFormByIdNoLoad(kOilPoolLight));

  // Its cell streaming in makes it, with its saved change form.
  restarted.GetNeighborsByPosition(kBleakFallsBarrow, kCellX, kCellY);
  const auto made = restarted.LookupFormByIdNoLoad(kOilPoolLight);
  REQUIRE(made);
  REQUIRE_FALSE(made->AsObjectReference()->IsDisabled());
}

TEST_CASE("An actor placed initially disabled is still not made when asked "
          "for by id",
          "[InitiallyDisabled][WorldState][espm]")
{
  const auto& browser = GetEspmLoader().GetBrowser();
  uint32_t switchedOff = 0;
  for (const auto& lookup : browser.GetDistinctRecordsByType("REFR")) {
    if (lookup.rec->GetType() == "ACHR" && (lookup.rec->GetFlags() & 0x800) &&
        !(lookup.rec->GetFlags() & 0x20)) {
      switchedOff = lookup.ToGlobalId(lookup.rec->GetId());
      break;
    }
  }
  REQUIRE(switchedOff != 0);

  WorldState world;
  AttachPlugins(world);
  world.npcEnabled = true;
  world.npcAllowEssential = true;
  world.npcAllowCrimeFaction = true;
  REQUIRE_FALSE(world.LookupFormById(switchedOff));
}
