#include "TestUtils.hpp"
#include <catch2/catch_all.hpp>
#include <chrono>
#include <filesystem>

#include "GetBaseActorValues.h"
#include "HitMessage.h"
#include "HitData.h"
#include "UpdateEquipmentMessage.h"
#include "PacketParser.h"
#include "SpellCastMessage.h"
#include "SpellcastingRobes.h"
#include "formulas/TES5DamageFormula.h"
#include "libespm/Loader.h"

namespace {
const auto kExtraWornTrue = [] {
  Inventory::ExtraData extra;
  extra.worn_ = true;
  return extra;
}();
const auto kExtraWornFalse = [] {
  Inventory::ExtraData extra;
  extra.worn_ = false;
  return extra;
}();

// THORNSWOOD (#1384): a worn piece whose name carries its condition, the way
// the gamemode writes it: "Iron Dagger (120%)".
Inventory::ExtraData WornNamed(const std::string& name, bool left = false)
{
  Inventory::ExtraData extra;
  if (left) {
    extra.wornLeft = true;
  } else {
    extra.worn_ = true;
  }
  extra.name = name;
  return extra;
}
}

// THORNSWOOD (Thornswood #8432): a weapon's blow is multiplied by its skill.
// These actors are people of the Player record's race, Nord, whose
// One-Handed is 20: 1 + 20 / 200. The checks of what a piece's name does
// read the blow without it.
constexpr float kNordOneHandedMult = 1.1f;

PartOne& GetPartOne();
espm::Loader& GetEspmLoader();
extern espm::Loader l;
using namespace std::chrono_literals;

TEST_CASE("Oakflesh reduces the damage of a punch while it is active",
          "[TES5DamageFormula][espm]")
{
  PartOne p;
  p.AttachEspm(&GetEspmLoader());
  DoConnect(p, 0);
  constexpr uint32_t actorId = 0xff000ABC;
  constexpr uint32_t attackerId = 0xff000ABD;
  constexpr uint32_t oakflesh = 0x5ad5c;
  p.CreateActor(actorId, { 0, 0, 0 }, 0, 0x3c);
  p.CreateActor(attackerId, { 0, 0, 0 }, 0, 0x3c);
  p.SetUserActor(0, actorId);
  auto& actor = p.worldState.GetFormAt<MpActor>(actorId);
  auto& attacker = p.worldState.GetFormAt<MpActor>(attackerId);
  auto now = std::chrono::system_clock::now();
  p.worldState.SetTimerClock([&] { return now; });
  actor.AddSpell(oakflesh);

  Equipment equipment;
  equipment.rightSpell = oakflesh;
  actor.SetEquipment(equipment);
  TES5DamageFormula formula{};
  HitData punch{};
  punch.aggressor = attackerId;
  punch.target = actorId;
  punch.source = 0x1f4;
  const float baseline = formula.CalculateDamage(attacker, actor, punch);
  REQUIRE(baseline > 0.f);

  RawMessageData raw{};
  raw.userId = 0;
  SpellCastMessage cast;
  cast.data.caster = 0x14;
  cast.data.spell = oakflesh;
  cast.data.castingSource = 0; // Only the right hand holds the spell.
  p.GetActionListener().OnSpellCast(raw, cast);
  CHECK(actor.GetHeldValueDelta(espm::ActorValue::DamageResist) == 0.f);

  cast.data.castingSource = 1;
  actor.RemoveSpell(oakflesh);
  p.GetActionListener().OnSpellCast(raw, cast);
  CHECK(actor.GetHeldValueDelta(espm::ActorValue::DamageResist) == 0.f);

  actor.AddSpell(oakflesh);
  p.GetActionListener().OnSpellCast(raw, cast);
  CHECK(actor.GetHeldValueDelta(espm::ActorValue::DamageResist) == 40.f);
  CHECK(formula.CalculateDamage(attacker, actor, punch) < baseline);

  now += 45s;
  p.GetActionListener().OnSpellCast(raw, cast);
  CHECK(actor.GetHeldValueDelta(espm::ActorValue::DamageResist) == 40.f);
  now += 16s;
  p.Tick();
  CHECK(actor.GetHeldValueDelta(espm::ActorValue::DamageResist) == 40.f);
  now += 45s;
  p.Tick();
  CHECK(actor.GetHeldValueDelta(espm::ActorValue::DamageResist) == 0.f);
  CHECK(formula.CalculateDamage(attacker, actor, punch) == baseline);

  p.worldState.SetTimerClock({});
}

TEST_CASE("A bound weapon works only while its cast and worn hand agree",
          "[TES5DamageFormula][espm][8784]")
{
  PartOne p;
  p.SetDamageFormula(std::make_unique<TES5DamageFormula>());
  p.AttachEspm(&GetEspmLoader());
  DoConnect(p, 0);
  constexpr uint32_t casterId = 0xff000ABC;
  constexpr uint32_t targetId = 0xff000ABD;
  constexpr uint32_t spellId = 0x211eb;
  constexpr uint32_t swordId = 0x58f5f;
  p.CreateActor(casterId, { 0, 0, 0 }, 0, 0x3c);
  p.CreateActor(targetId, { 0, 20, 0 }, 0, 0x3c);
  p.SetUserActor(0, casterId);
  auto& caster = p.worldState.GetFormAt<MpActor>(casterId);
  auto& target = p.worldState.GetFormAt<MpActor>(targetId);
  auto now = std::chrono::system_clock::now();
  p.worldState.SetTimerClock([&] { return now; });
  RawMessageData raw{};
  raw.userId = 0;

  Equipment selected;
  selected.rightSpell = spellId;
  caster.SetEquipment(selected);
  SpellCastMessage cast;
  cast.data.caster = 0x14;
  cast.data.target = 0x14;
  cast.data.spell = spellId;
  cast.data.castingSource = 1;
  auto report = [&](bool rightHand) {
    UpdateEquipmentMessage message;
    message.idx = caster.GetIdx();
    message.data.inv.entries.emplace_back(
      swordId, 1, WornNamed("", !rightHand));
    p.GetActionListener().OnUpdateEquipment(raw, message);
  };

  p.GetActionListener().OnSpellCast(raw, cast);
  report(true);
  CHECK_FALSE(caster.HasActiveBoundWeapon(swordId, now));

  caster.AddSpell(spellId);
  caster.SetEquipment(selected);
  p.GetActionListener().OnSpellCast(raw, cast);
  CHECK_FALSE(caster.HasActiveBoundWeapon(swordId, now));
  report(false);
  CHECK_FALSE(caster.HasActiveBoundWeapon(swordId, now));
  report(true);
  REQUIRE(caster.HasActiveBoundWeapon(swordId, now));
  CHECK_FALSE(caster.GetInventory().HasItem(swordId));
  CHECK_FALSE(caster.GetEquipment().inv.HasItem(swordId));

  HitMessage hit;
  hit.data.aggressor = 0x14;
  hit.data.target = targetId;
  hit.data.source = swordId;
  const auto fullHealth = target.GetActorValues().healthPercentage;
  caster.SetLastHitTime(targetId, std::chrono::steady_clock::now() - 10s);
  p.GetActionListener().OnHit(raw, hit);
  CHECK(target.GetActorValues().healthPercentage < fullHealth);

  CHECK(caster.HasActiveBoundWeapon(swordId, now + 119s));
  CHECK_FALSE(caster.HasActiveBoundWeapon(swordId, now + 120s));
  UpdateEquipmentMessage empty;
  empty.idx = caster.GetIdx();
  p.GetActionListener().OnUpdateEquipment(raw, empty);
  CHECK_FALSE(caster.HasActiveBoundWeapon(swordId, now));
  report(true);
  CHECK_FALSE(caster.HasActiveBoundWeapon(swordId, now));

  caster.SetEquipment(selected);
  p.GetActionListener().OnSpellCast(raw, cast);
  report(true);
  REQUIRE(caster.HasActiveBoundWeapon(swordId, now));
  caster.InvalidateRuntimeIdentity();
  CHECK_FALSE(caster.HasActiveBoundWeapon(swordId, now));
  p.worldState.SetTimerClock({});
}

TEST_CASE("Only a worn body robe qualifies for ordinary hand spells",
          "[SpellcastingRobes]")
{
  using Spell = espm::SPEL;
  Spell::SPITData spell;
  spell.castType = Spell::CastType::FireAndForget;
  CHECK(SpellcastingRobes::IsHandSpell(&spell));
  spell.castType = Spell::CastType::Concentration;
  CHECK(SpellcastingRobes::IsHandSpell(&spell));
  spell.type = Spell::SpellType::LesserPower;
  CHECK_FALSE(SpellcastingRobes::IsHandSpell(&spell));
  spell.type = Spell::SpellType::Spell;
  spell.castType = Spell::CastType::ConstantEffect;
  CHECK_FALSE(SpellcastingRobes::IsHandSpell(&spell));
  CHECK_FALSE(SpellcastingRobes::IsHandSpell(nullptr));

  constexpr auto body = 1u << 2;
  CHECK(SpellcastingRobes::IsRobe("ClothesMonkRobesColorGrey", body, true));
  CHECK(SpellcastingRobes::IsRobe("ClothesExecutionerRobes", body, true));
  CHECK_FALSE(SpellcastingRobes::IsRobe("ClothesFarmClothes01", body, true));
  CHECK_FALSE(SpellcastingRobes::IsRobe("EnchClothesRobesMageHoodNovice", 1u, true));
  CHECK_FALSE(SpellcastingRobes::IsRobe("HeavyMageRobe", body, false));

  constexpr uint32_t starterRobe = 0x10cff1;
  constexpr uint32_t farmClothes = 0x1be1a;
  const std::vector<uint32_t> robes{ starterRobe };
  Equipment equipment;
  equipment.inv.entries = {
    { farmClothes, 1, kExtraWornTrue },
    { starterRobe, 1, kExtraWornFalse },
  };
  CHECK_FALSE(SpellcastingRobes::HasWornRobe(equipment, robes));
  equipment.inv.entries.back().SetWorn(Inventory::Worn::Right);
  CHECK(SpellcastingRobes::HasWornRobe(equipment, robes));
  equipment.inv.entries.back().count = 0;
  CHECK_FALSE(SpellcastingRobes::HasWornRobe(equipment, robes));
}

TEST_CASE("Thornswood applies an ordinary spell only with a worn robe",
          "[SpellcastingRobes][espm]")
{
  using std::filesystem::path;
  auto files = GetEspmLoader().GetFileNames();
  // The real Content plugin is an optional extra on a local build host.
  // It identifies the Thornswood world. The two garments use Skyrim.esm.
  const auto content = path(GetDataDir()) / "Thornswood-Content.esp";
  if (!std::filesystem::is_regular_file(content)) {
    SKIP("Thornswood-Content.esp is needed for the live-collection fixture");
  }
  std::vector<path> pluginFiles(files.begin(), files.end());
  pluginFiles.emplace_back(content.filename());
  espm::Loader loader(GetDataDir(), pluginFiles);
  PartOne server;
  server.AttachEspm(&loader);
  const auto* robes = server.worldState.GetSpellcastingRobes();
  REQUIRE(robes);
  constexpr uint32_t robe = 0x10cff1;
  constexpr uint32_t apron = 0x05b69f;
  constexpr uint32_t hood = 0x10cea8;
  CHECK(std::binary_search(robes->begin(), robes->end(), robe));
  CHECK_FALSE(std::binary_search(robes->begin(), robes->end(), apron));
  CHECK_FALSE(std::binary_search(robes->begin(), robes->end(), hood));

  DoConnect(server, 0);
  constexpr uint32_t actorId = 0xff000abc;
  constexpr uint32_t oakflesh = 0x5ad5c;
  server.CreateActor(actorId, { 0, 0, 0 }, 0, 0x3c);
  server.SetUserActor(0, actorId);
  auto& actor = server.worldState.GetFormAt<MpActor>(actorId);
  actor.AddSpell(oakflesh);
  Equipment equipment;
  equipment.rightSpell = oakflesh;
  equipment.inv.entries = {{ apron, 1, kExtraWornTrue },
                           { robe, 1, kExtraWornFalse }};
  actor.SetEquipment(equipment);
  RawMessageData raw{};
  raw.userId = 0;
  SpellCastMessage cast;
  cast.data.caster = 0x14;
  cast.data.spell = oakflesh;
  cast.data.castingSource = 1;
  server.GetActionListener().OnSpellCast(raw, cast);
  CHECK(actor.GetHeldValueDelta(espm::ActorValue::DamageResist) == 0.f);

  equipment.inv.entries.front().SetWorn(Inventory::Worn::None);
  equipment.inv.entries.back().SetWorn(Inventory::Worn::Right);
  actor.SetEquipment(equipment);
  server.GetActionListener().OnSpellCast(raw, cast);
  CHECK(actor.GetHeldValueDelta(espm::ActorValue::DamageResist) == 40.f);
}

TEST_CASE("Formula takes weapon damage into account", "[TES5DamageFormula]")
{
  PartOne& p = GetPartOne();
  DoConnect(p, 0);
  p.CreateActor(0xff000000, { 0, 0, 0 }, 0, 0x3c);
  p.SetUserActor(0, 0xff000000);
  auto& ac = p.worldState.GetFormAt<MpActor>(0xff000000);

  ac.SetEquipment(Equipment());

  RawMessageData rawMsgData;
  rawMsgData.userId = 0;
  HitData hitData;
  hitData.target = 0x14;
  hitData.aggressor = 0x14;
  hitData.source = 0x0001397E; // iron dagger 4 damage

  TES5DamageFormula formula{};
  // 4, times the Nord person's One-Handed 20.
  REQUIRE(formula.CalculateDamage(ac, ac, hitData) == Catch::Approx(4.4f));

  p.DestroyActor(0xff000000);
  DoDisconnect(p, 0);
}

TEST_CASE("Damage is reduced based on target's armor", "[TES5DamageFormula]")
{
  PartOne& p = GetPartOne();
  DoConnect(p, 0);
  p.CreateActor(0xff000000, { 0, 0, 0 }, 0, 0x3c);
  p.SetUserActor(0, 0xff000000);
  auto& ac = p.worldState.GetFormAt<MpActor>(0xff000000);

  RawMessageData rawMsgData;
  rawMsgData.userId = 0;
  HitData hitData;
  hitData.target = 0x14;
  hitData.aggressor = 0x14;
  hitData.source = 0x0001397E; // iron dagger 4 damage

  // 77382 = 0x12e46: Iron Gauntlets, rating = 10
  // 77387 = 0x12e4b: Iron Boots, rating = 10
  // 77389 = 0x12e4d: Iron Helmet, rating = 15
  // Total rating for worn armor: 10 + 10 = 20

  Equipment eq;
  eq.inv.entries.push_back(Inventory::Entry(77382, 1, kExtraWornTrue));
  eq.inv.entries.push_back(Inventory::Entry(77387, 1, kExtraWornTrue));
  eq.inv.entries.push_back(Inventory::Entry(77389, 1, kExtraWornFalse));
  ac.SetEquipment(eq);

  TES5DamageFormula formula{};
  // 4 * 1.1 (the skill) * 0.01 * (100 - 20 * .12) = 4.2944
  REQUIRE(formula.CalculateDamage(ac, ac, hitData) ==
          Catch::Approx(3.904f * kNordOneHandedMult));

  auto repeatativeEntry = Inventory::Entry(77382, 1, kExtraWornTrue);
  Equipment eq2;

  for (int i = 0; i < 70; i++) {
    eq2.inv.entries.push_back(repeatativeEntry);
  }

  // Total rating for worn armor: 10 * 70 = 700
  ac.SetEquipment(eq2);

  // Armor rating is 700 * 0.12% = 84%
  // But fMaxArmorRating = 80%
  // 4 * 1.1 * 0.01 * (100 - 80) = 4.4 * 0.2 = 0.88
  REQUIRE(formula.CalculateDamage(ac, ac, hitData) ==
          Catch::Approx(0.8f * kNordOneHandedMult));

  p.DestroyActor(0xff000000);
  DoDisconnect(p, 0);
}

TEST_CASE("Formula is race-dependent for unarmed attack",
          "[TES5DamageFormula]")
{
  PartOne& p = GetPartOne();
  DoConnect(p, 0);
  p.CreateActor(0xff000000, { 0, 0, 0 }, 0, 0x3c);
  p.SetUserActor(0, 0xff000000);
  // Nord bu default
  auto& ac = p.worldState.GetFormAt<MpActor>(0xff000000);
  ac.SetEquipment(Equipment());

  RawMessageData rawMsgData;
  rawMsgData.userId = 0;
  HitData hitData;
  hitData.target = 0x14;
  hitData.aggressor = 0x14;
  hitData.source = 0x1f4; // unarmed attack

  {
    TES5DamageFormula formula{};
    REQUIRE(formula.CalculateDamage(ac, ac, hitData) == 4.0f);
  }

  Appearance appearance;
  appearance.raceId = 0x13745; // KhajiitRace
  ac.SetAppearance(&appearance);
  ac.SetPercentages({ 1, 1, 1 });

  {
    // The race's 10, and Thornswood #8416: the RaceKhajiitClaws ability's
    // +12 UnarmedDamage, which the game adds and the server left out.
    TES5DamageFormula formula{};
    REQUIRE(formula.CalculateDamage(ac, ac, hitData) == 22.0f);
  }

  p.DestroyActor(0xff000000);
  DoDisconnect(p, 0);
}

TEST_CASE("THORNSWOOD: a weapon at 120% condition does 5% more damage",
          "[TES5DamageFormula]")
{
  PartOne& p = GetPartOne();
  DoConnect(p, 0);
  p.CreateActor(0xff000000, { 0, 0, 0 }, 0, 0x3c);
  p.SetUserActor(0, 0xff000000);
  auto& ac = p.worldState.GetFormAt<MpActor>(0xff000000);

  HitData hitData;
  hitData.target = 0x14;
  hitData.aggressor = 0x14;
  hitData.source = 0x0001397E; // iron dagger 4 damage

  TES5DamageFormula formula{};
  auto with = [&](std::vector<Inventory::Entry> entries) {
    Equipment eq;
    eq.inv.entries = std::move(entries);
    ac.SetEquipment(eq);
    return formula.CalculateDamage(ac, ac, hitData) / kNordOneHandedMult;
  };

  REQUIRE(with({ Inventory::Entry(0x1397E, 1,
                                  WornNamed("Iron Dagger (120%)")) }) ==
          Catch::Approx(4.2f));
  // Held to 120, the way the gamemode holds it.
  REQUIRE(with({ Inventory::Entry(0x1397E, 1,
                                  WornNamed("Iron Dagger (130%)")) }) ==
          Catch::Approx(4.2f));
  REQUIRE(
    with({ Inventory::Entry(0x1397E, 1, WornNamed("Iron Dagger (119%)")) }) ==
    Catch::Approx(4.0f));
  REQUIRE(with({ Inventory::Entry(0x1397E, 1, WornNamed("Iron Dagger")) }) ==
          Catch::Approx(4.0f));
  REQUIRE(with({ Inventory::Entry(0x1397E, 1, kExtraWornTrue) }) ==
          Catch::Approx(4.0f));
  REQUIRE(
    with({ Inventory::Entry(0x1397E, 1, WornNamed("Iron Dagger (12a%)")) }) ==
    Catch::Approx(4.0f));
  // Carried and not worn is not the weapon that struck.
  {
    Inventory::ExtraData carried;
    carried.name = "Iron Dagger (120%)";
    REQUIRE(with({ Inventory::Entry(0x1397E, 1, carried) }) ==
            Catch::Approx(4.0f));
  }
  // Another weapon at 120% does not lend this one its buff.
  REQUIRE(
    with({ Inventory::Entry(0x12EB7, 1, WornNamed("Iron Sword (120%)")) }) ==
    Catch::Approx(4.0f));
  // Two of the same dagger, one in each hand: HitData names no hand, so the
  // buff is given only when both are at 120%.
  REQUIRE(
    with({ Inventory::Entry(0x1397E, 1, WornNamed("Iron Dagger (120%)")),
           Inventory::Entry(0x1397E, 1, WornNamed("Iron Dagger", true)) }) ==
    Catch::Approx(4.0f));
  REQUIRE(with({ Inventory::Entry(0x1397E, 1,
                                  WornNamed("Iron Dagger (120%)")),
                 Inventory::Entry(0x1397E, 1,
                                  WornNamed("Iron Dagger (120%)", true)) }) ==
          Catch::Approx(4.2f));

  p.DestroyActor(0xff000000);
  DoDisconnect(p, 0);
}

TEST_CASE("THORNSWOOD: an armour piece at 120% condition gives 5% more of its "
          "rating",
          "[TES5DamageFormula]")
{
  PartOne& p = GetPartOne();
  DoConnect(p, 0);
  p.CreateActor(0xff000000, { 0, 0, 0 }, 0, 0x3c);
  p.SetUserActor(0, 0xff000000);
  auto& ac = p.worldState.GetFormAt<MpActor>(0xff000000);

  HitData hitData;
  hitData.target = 0x14;
  hitData.aggressor = 0x14;
  hitData.source = 0x0001397E; // iron dagger 4 damage, carried in no hand

  TES5DamageFormula formula{};

  // 77382 = 0x12e46: Iron Gauntlets, rating = 10
  // 77387 = 0x12e4b: Iron Boots, rating = 10
  Equipment plain;
  plain.inv.entries.push_back(Inventory::Entry(77382, 1, kExtraWornTrue));
  plain.inv.entries.push_back(Inventory::Entry(77387, 1, kExtraWornTrue));
  ac.SetEquipment(plain);
  // 4 * 0.01 * (100 - 20 * .12) = 3.904
  REQUIRE(formula.CalculateDamage(ac, ac, hitData) / kNordOneHandedMult ==
          Catch::Approx(3.904f));

  // The gauntlets at 120%: 10 * 1.05 + 10 = 20.5
  // 4 * 0.01 * (100 - 20.5 * .12) = 3.9016
  Equipment one;
  one.inv.entries.push_back(
    Inventory::Entry(77382, 1, WornNamed("Iron Gauntlets (120%)")));
  one.inv.entries.push_back(Inventory::Entry(77387, 1, kExtraWornTrue));
  ac.SetEquipment(one);
  REQUIRE(formula.CalculateDamage(ac, ac, hitData) / kNordOneHandedMult ==
          Catch::Approx(3.9016f));

  // Both at 120%: 21 -> 4 * 0.01 * (100 - 21 * .12) = 3.8992
  Equipment both;
  both.inv.entries.push_back(
    Inventory::Entry(77382, 1, WornNamed("Iron Gauntlets (120%)")));
  both.inv.entries.push_back(
    Inventory::Entry(77387, 1, WornNamed("Iron Boots (120%)")));
  ac.SetEquipment(both);
  REQUIRE(formula.CalculateDamage(ac, ac, hitData) / kNordOneHandedMult ==
          Catch::Approx(3.8992f));

  // From 100% to 119% is a plain piece, and a piece carried at 120% gives
  // nothing.
  Equipment worse;
  worse.inv.entries.push_back(
    Inventory::Entry(77382, 1, WornNamed("Iron Gauntlets (119%)")));
  worse.inv.entries.push_back(Inventory::Entry(77387, 1, kExtraWornTrue));
  {
    Inventory::ExtraData carried;
    carried.name = "Iron Helmet (120%)";
    worse.inv.entries.push_back(Inventory::Entry(77389, 1, carried));
  }
  ac.SetEquipment(worse);
  REQUIRE(formula.CalculateDamage(ac, ac, hitData) / kNordOneHandedMult ==
          Catch::Approx(3.904f));

  p.DestroyActor(0xff000000);
  DoDisconnect(p, 0);
}

TEST_CASE("THORNSWOOD: a worn piece loses up to a quarter as it wears below "
          "100%",
          "[TES5DamageFormula]")
{
  // Thornswood #8611, Patrick's answer C on 13 December 2026.
  PartOne& p = GetPartOne();
  DoConnect(p, 0);
  p.CreateActor(0xff000000, { 0, 0, 0 }, 0, 0x3c);
  p.SetUserActor(0, 0xff000000);
  auto& ac = p.worldState.GetFormAt<MpActor>(0xff000000);

  HitData hitData;
  hitData.target = 0x14;
  hitData.aggressor = 0x14;
  hitData.source = 0x0001397E; // iron dagger 4 damage

  TES5DamageFormula formula{};
  auto with = [&](std::vector<Inventory::Entry> entries) {
    Equipment eq;
    eq.inv.entries = std::move(entries);
    ac.SetEquipment(eq);
    return formula.CalculateDamage(ac, ac, hitData) / kNordOneHandedMult;
  };
  auto dagger = [&](const char* name) {
    return with({ Inventory::Entry(0x1397E, 1, WornNamed(name)) });
  };

  REQUIRE(dagger("Iron Dagger (100%)") == Catch::Approx(4.0f));
  REQUIRE(dagger("Iron Dagger (99%)") == Catch::Approx(3.99f));
  REQUIRE(dagger("Iron Dagger (85%)") == Catch::Approx(3.85f));
  REQUIRE(dagger("Iron Dagger (50%)") == Catch::Approx(3.5f));
  REQUIRE(dagger("Iron Dagger (0%)") == Catch::Approx(3.0f));
  // With its quality: 4 * 1.1 * 0.875 = 3.85
  REQUIRE(dagger("Iron Dagger (Masterwork) (50%)") == Catch::Approx(3.85f));
  // Two of the same dagger, one in each hand: the hit counts as the weaker.
  REQUIRE(
    with({ Inventory::Entry(0x1397E, 1, WornNamed("Iron Dagger (120%)")),
           Inventory::Entry(0x1397E, 1,
                            WornNamed("Iron Dagger (0%)", true)) }) ==
    Catch::Approx(3.0f));

  // Armour: 77382 = 0x12e46 Iron Gauntlets and 77387 = 0x12e4b Iron Boots,
  // rating 10 each, against the same dagger.
  auto gauntlets = [&](const char* name) {
    Equipment eq;
    eq.inv.entries.push_back(Inventory::Entry(77382, 1, WornNamed(name)));
    eq.inv.entries.push_back(Inventory::Entry(77387, 1, kExtraWornTrue));
    ac.SetEquipment(eq);
    hitData.source = 0x0001397E;
    return formula.CalculateDamage(ac, ac, hitData) / kNordOneHandedMult;
  };
  // 10 * 0.875 + 10 = 18.75 -> 4 * 0.01 * (100 - 18.75 * .12) = 3.91
  REQUIRE(gauntlets("Iron Gauntlets (50%)") == Catch::Approx(3.91f));
  // 10 * 0.75 + 10 = 17.5 -> 4 * 0.01 * (100 - 17.5 * .12) = 3.916
  REQUIRE(gauntlets("Iron Gauntlets (0%)") == Catch::Approx(3.916f));

  p.DestroyActor(0xff000000);
  DoDisconnect(p, 0);
}

TEST_CASE("THORNSWOOD: a crude or masterwork weapon does a tenth less or more "
          "damage",
          "[TES5DamageFormula]")
{
  PartOne& p = GetPartOne();
  DoConnect(p, 0);
  p.CreateActor(0xff000000, { 0, 0, 0 }, 0, 0x3c);
  p.SetUserActor(0, 0xff000000);
  auto& ac = p.worldState.GetFormAt<MpActor>(0xff000000);

  HitData hitData;
  hitData.target = 0x14;
  hitData.aggressor = 0x14;
  hitData.source = 0x0001397E; // iron dagger 4 damage

  TES5DamageFormula formula{};
  auto with = [&](std::vector<Inventory::Entry> entries) {
    Equipment eq;
    eq.inv.entries = std::move(entries);
    ac.SetEquipment(eq);
    return formula.CalculateDamage(ac, ac, hitData) / kNordOneHandedMult;
  };

  REQUIRE(with({ Inventory::Entry(0x1397E, 1,
                                  WornNamed("Iron Dagger (Masterwork)")) }) ==
          Catch::Approx(4.4f));
  REQUIRE(
    with({ Inventory::Entry(0x1397E, 1, WornNamed("Iron Dagger (Crude)")) }) ==
    Catch::Approx(3.6f));
  // The condition goes after the quality, and both count.
  REQUIRE(with({ Inventory::Entry(
            0x1397E, 1, WornNamed("Iron Dagger (Masterwork) (120%)")) }) ==
          Catch::Approx(4.62f));
  // Crude, and worn to 85%: 4 * 0.9 * (1 - 0.25 * 0.15) = 3.465
  REQUIRE(with({ Inventory::Entry(0x1397E, 1,
                                  WornNamed("Iron Dagger (Crude) (85%)")) }) ==
          Catch::Approx(3.465f));
  // A Master Weaver's mark in front changes nothing.
  REQUIRE(
    with({ Inventory::Entry(
      0x1397E, 1, WornNamed("Master-Lined Iron Dagger (Masterwork)")) }) ==
    Catch::Approx(4.4f));
  // Only the tier as the gamemode writes it.
  REQUIRE(with({ Inventory::Entry(0x1397E, 1,
                                  WornNamed("Iron Dagger(Masterwork)")) }) ==
          Catch::Approx(4.0f));
  REQUIRE(with({ Inventory::Entry(
            0x1397E, 1, WornNamed("Iron Dagger (Masterwork) x")) }) ==
          Catch::Approx(4.0f));
  REQUIRE(with({ Inventory::Entry(0x1397E, 1, WornNamed(" (Masterwork)")) }) ==
          Catch::Approx(4.0f));
  // Carried and not worn is not the weapon that struck.
  {
    Inventory::ExtraData carried;
    carried.name = "Iron Dagger (Masterwork)";
    REQUIRE(with({ Inventory::Entry(0x1397E, 1, carried) }) ==
            Catch::Approx(4.0f));
  }
  // Two of the same dagger, one in each hand: the hit counts as the weaker.
  REQUIRE(
    with({ Inventory::Entry(0x1397E, 1, WornNamed("Iron Dagger (Masterwork)")),
           Inventory::Entry(0x1397E, 1, WornNamed("Iron Dagger", true)) }) ==
    Catch::Approx(4.0f));
  REQUIRE(
    with({ Inventory::Entry(0x1397E, 1, WornNamed("Iron Dagger (Masterwork)")),
           Inventory::Entry(0x1397E, 1,
                            WornNamed("Iron Dagger (Crude)", true)) }) ==
    Catch::Approx(3.6f));
  REQUIRE(
    with({ Inventory::Entry(0x1397E, 1, WornNamed("Iron Dagger (Masterwork)")),
           Inventory::Entry(0x1397E, 1,
                            WornNamed("Iron Dagger (Masterwork)", true)) }) ==
    Catch::Approx(4.4f));

  p.DestroyActor(0xff000000);
  DoDisconnect(p, 0);
}

TEST_CASE("THORNSWOOD: a crude or masterwork armour piece gives a tenth less "
          "or more of its rating",
          "[TES5DamageFormula]")
{
  PartOne& p = GetPartOne();
  DoConnect(p, 0);
  p.CreateActor(0xff000000, { 0, 0, 0 }, 0, 0x3c);
  p.SetUserActor(0, 0xff000000);
  auto& ac = p.worldState.GetFormAt<MpActor>(0xff000000);

  HitData hitData;
  hitData.target = 0x14;
  hitData.aggressor = 0x14;
  hitData.source = 0x0001397E; // iron dagger 4 damage, carried in no hand

  TES5DamageFormula formula{};
  auto with = [&](const char* gauntlets) {
    Equipment eq;
    // 77382 = 0x12e46: Iron Gauntlets, rating = 10
    // 77387 = 0x12e4b: Iron Boots, rating = 10
    eq.inv.entries.push_back(Inventory::Entry(77382, 1, WornNamed(gauntlets)));
    eq.inv.entries.push_back(Inventory::Entry(77387, 1, kExtraWornTrue));
    ac.SetEquipment(eq);
    return formula.CalculateDamage(ac, ac, hitData) / kNordOneHandedMult;
  };

  // 11 + 10 = 21 -> 4 * 0.01 * (100 - 21 * .12) = 3.8992
  REQUIRE(with("Iron Gauntlets (Masterwork)") == Catch::Approx(3.8992f));
  // 9 + 10 = 19 -> 4 * 0.01 * (100 - 19 * .12) = 3.9088
  REQUIRE(with("Iron Gauntlets (Crude)") == Catch::Approx(3.9088f));
  // 10 * 1.05 * 1.1 + 10 = 21.55 -> 4 * 0.01 * (100 - 21.55 * .12) = 3.89656
  REQUIRE(with("Iron Gauntlets (Masterwork) (120%)") ==
          Catch::Approx(3.89656f));
  // A plain name is the piece as its record has it.
  REQUIRE(with("Iron Gauntlets") == Catch::Approx(3.904f));

  p.DestroyActor(0xff000000);
  DoDisconnect(p, 0);
}
