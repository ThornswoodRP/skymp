#include "TestUtils.hpp"
#include <catch2/catch_all.hpp>

#include "ActionListener.h"

PartOne& GetPartOne();

TEST_CASE("Animations system processes animation events correctly",
          "[AnimationSystem]")
{
  PartOne& p = GetPartOne();
  p.animationSystem.Init(&p.worldState);

  DoConnect(p, 0);
  p.CreateActor(0xff000000, { 0, 0, 0 }, 0, 0x3c);
  p.SetUserActor(0, 0xff000000);

  auto& actor = p.worldState.GetFormAt<MpActor>(0xff000000);
  AnimationData data;

  // Normally, stamina is not consumed when playing animations
  data.animEventName = "attackStart";
  REQUIRE(actor.GetChangeForm().actorValues.staminaPercentage == 1.f);
  p.animationSystem.Process(&actor, data);
  REQUIRE(actor.GetChangeForm().actorValues.staminaPercentage == 1.f);
  data.animEventName = "JumpStandingStart";
  REQUIRE(actor.GetChangeForm().actorValues.staminaPercentage == 1.f);
  p.animationSystem.Process(&actor, data);
  REQUIRE(actor.GetChangeForm().actorValues.staminaPercentage == 1.f);

  // Sweetpie
  {
    auto withSweetPie = p.worldState.espmFiles.GetFileNames();
    withSweetPie.push_back("SweetPie.esp");
    p.worldState.espmFiles = espm::LoadOrder::FullPlugins(withSweetPie);
  }
  p.animationSystem.Init(&p.worldState);

  data.animEventName = "attackStart";
  REQUIRE(actor.GetChangeForm().actorValues.staminaPercentage == 1.f);
  p.animationSystem.Process(&actor, data);
  // attackStart consumes 7 points of stamina
  REQUIRE(actor.GetChangeForm().actorValues.staminaPercentage == 0.93f);
  data.animEventName = "JumpStandingStart";
  REQUIRE(actor.GetChangeForm().actorValues.staminaPercentage == 0.93f);
  p.animationSystem.Process(&actor, data);
  // JumpStandingStart consumes 10 points of stamina
  REQUIRE(actor.GetChangeForm().actorValues.staminaPercentage == 0.83f);

  // Thornswood #9063 (upstream skymp #1989): an attack costs the stamina of
  // the weapons it swings, not of every weapon held.
  p.animationSystem.SetWeaponStaminaModifiers(
    { { "WeapTypeSword", 9.f }, { "WeapTypeDagger", 5.f } });
  {
    Inventory::ExtraData right;
    right.worn_ = true;
    Inventory::ExtraData left;
    left.wornLeft = true;
    Equipment eq;
    eq.inv.entries.push_back(Inventory::Entry(0x12eb7, 1, right)); // sword
    eq.inv.entries.push_back(Inventory::Entry(0x1397e, 1, left)); // dagger
    actor.SetEquipment(eq);
  }
  data.animEventName = "attackStart";
  p.animationSystem.Process(&actor, data);
  REQUIRE(actor.GetChangeForm().actorValues.staminaPercentage ==
          Catch::Approx(0.74f));
  data.animEventName = "attackStartLeftHand";
  p.animationSystem.Process(&actor, data);
  REQUIRE(actor.GetChangeForm().actorValues.staminaPercentage ==
          Catch::Approx(0.69f));
  data.animEventName = "attackStartDualWield";
  p.animationSystem.Process(&actor, data);
  REQUIRE(actor.GetChangeForm().actorValues.staminaPercentage ==
          Catch::Approx(0.55f));
  actor.SetEquipment(Equipment());
  p.animationSystem.SetWeaponStaminaModifiers({});
}
