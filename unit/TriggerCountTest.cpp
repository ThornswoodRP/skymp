#include "TestUtils.hpp"
#include <catch2/catch_all.hpp>

#include "MpActor.h"
#include "MpObjectReference.h"
#include "script_classes/PapyrusObjectReference.h"

PartOne& GetPartOne();

// THORNSWOOD (Thornswood #9022). The game's pressure plates ask
// ObjectReference.GetTriggerObjectCount once a second for what stands on
// them (dunSerpentsBluffPressurePlate). The server answers from who is
// inside the trigger volume now, and an actor that goes out of reach while
// inside has left it.
namespace {
MpObjectReference& PlaceTrigger(PartOne& partOne, uint32_t formId,
                                const NiPoint3& pos)
{
  auto refr = std::make_unique<MpObjectReference>(
    LocationalData{ pos, {}, FormDesc::Tamriel() },
    partOne.CreateFormCallbacks(), 0, "ACTI", NiPoint3(50, 50, 50));
  partOne.worldState.AddForm(std::move(refr), formId);
  auto& placed = partOne.worldState.GetFormAt<MpObjectReference>(formId);
  placed.ForceSubscriptionsUpdate();
  return placed;
}
}

TEST_CASE("GetTriggerObjectCount counts who stands inside a trigger",
          "[PartOne][Trigger]")
{
  auto& p = GetPartOne();
  DoConnect(p, 0);
  p.CreateActor(0xff000000, { 1000, 1000, 0 }, 0, 0x3c);
  p.SetUserActor(0, 0xff000000);
  auto& actor = p.worldState.GetFormAt<MpActor>(0xff000000);

  auto& plate = PlaceTrigger(p, 0xff00b001, { 1000, 1000, 0 });
  PapyrusObjectReference papyrus;

  actor.SetPos({ 1200, 1000, 0 });
  p.worldState.Tick();
  CHECK(plate.GetTriggerObjectCount() == 0);
  CHECK(papyrus.GetTriggerObjectCount(plate.ToVarValue(), {}) == VarValue(0));

  // Onto the plate.
  actor.SetPos({ 1010, 1000, 10 });
  p.worldState.Tick();
  CHECK(plate.GetTriggerObjectCount() == 1);
  CHECK(papyrus.GetTriggerObjectCount(plate.ToVarValue(), {}) == VarValue(1));

  // Off it again, still near.
  actor.SetPos({ 1200, 1000, 0 });
  p.worldState.Tick();
  CHECK(plate.GetTriggerObjectCount() == 0);

  // Onto it, then out of reach in one step: it has left the trigger.
  actor.SetPos({ 1010, 1000, 10 });
  p.worldState.Tick();
  CHECK(plate.GetTriggerObjectCount() == 1);
  actor.SetPos({ 400000, 400000, 0 });
  p.worldState.Tick();
  CHECK(plate.GetTriggerObjectCount() == 0);

  // Back near, but not on it: it is not counted from before.
  actor.SetPos({ 1200, 1000, 0 });
  p.worldState.Tick();
  CHECK(plate.GetTriggerObjectCount() == 0);

  // A disabled trigger counts nobody.
  actor.SetPos({ 1010, 1000, 10 });
  p.worldState.Tick();
  plate.Disable();
  CHECK(plate.GetTriggerObjectCount() == 0);

  // A disabled trigger that is destroyed leaves no neighbour listing it.
  MpObjectReference* platePointer = &plate;
  p.worldState.DestroyForm(0xff00b001);
  CHECK(actor.GetListeners().count(platePointer) == 0);
  CHECK(actor.GetEmitters().count(platePointer) == 0);
  actor.SetPos({ 1200, 1000, 0 });
  p.worldState.Tick();

  p.DestroyActor(0xff000000);
  DoDisconnect(p, 0);
}

// THORNSWOOD (Thornswood #8991). A trigger inside a model (a pressure
// plate's) counts who stands in it like any other, and its reference is sent
// to the person who comes near, because it is drawn: a plate that went down
// is seen down by somebody who arrives later. An XPRM box is drawn by
// nothing and is not sent.
TEST_CASE("A trigger in a model is counted and sent to people near it",
          "[PartOne][Trigger][8991]")
{
  auto& p = GetPartOne();
  auto addTrigger = [&](uint32_t formId, const NiPoint3& pos, bool inModel) {
    auto refr = std::make_unique<MpObjectReference>(
      LocationalData{ pos, {}, FormDesc::Tamriel() }, p.CreateFormCallbacks(),
      0, "ACTI", NiPoint3(40, 40, 7), Primitive::Shape::Box);
    if (inModel) {
      refr->SetModelTriggers(
        { { { 0, 0, 7 }, { 40, 40, 7 }, Primitive::Shape::Box, 12 } });
    }
    p.worldState.AddForm(std::move(refr), formId);
    auto* placed = &p.worldState.GetFormAt<MpObjectReference>(formId);
    // On the grid, as a placed reference is once its cell loads.
    placed->ForceSubscriptionsUpdate();
    return placed;
  };
  auto* plate = addTrigger(0xff00b011, { 3000, 3000, 0 }, true);
  auto* box = addTrigger(0xff00b012, { 3100, 3000, 0 }, false);
  CHECK(plate->IsPrimitiveInModel());
  CHECK_FALSE(box->IsPrimitiveInModel());

  p.Messages().clear();
  DoConnect(p, 0);
  p.CreateActor(0xff000000, { 3000, 3200, 0 }, 0, 0x3c);
  p.SetUserActor(0, 0xff000000);
  auto& actor = p.worldState.GetFormAt<MpActor>(0xff000000);

  auto createsFor = [&](uint32_t refrId) {
    int n = 0;
    for (const auto& m : p.Messages()) {
      if (m.userId == 0 && m.j["t"] == MsgType::CreateActor &&
          m.j["refrId"] == refrId) {
        ++n;
      }
    }
    return n;
  };
  CHECK(createsFor(0xff00b011) == 1);
  CHECK(createsFor(0xff00b012) == 0);

  // The plate's box is 7 up from its origin: feet on its top are in.
  actor.SetPos({ 3010, 3000, 9 });
  p.worldState.Tick();
  CHECK(plate->GetTriggerObjectCount() == 1);
  actor.SetPos({ 3000, 3050, 9 });
  p.worldState.Tick();
  CHECK(plate->GetTriggerObjectCount() == 0);
  actor.SetPos({ 3000, 3000, 20 });
  p.worldState.Tick();
  CHECK(plate->GetTriggerObjectCount() == 0);

  p.DestroyActor(0xff000000);
  DoDisconnect(p, 0);
  p.worldState.DestroyForm(0xff00b011);
  p.worldState.DestroyForm(0xff00b012);
}
