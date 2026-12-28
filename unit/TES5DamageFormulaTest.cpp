#include "TestUtils.hpp"
#include <algorithm>
#include <catch2/catch_all.hpp>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <vector>

#include "GetBaseActorValues.h"
#include "HitMessage.h"
#include "HitData.h"
#include "UpdateEquipmentMessage.h"
#include "PacketParser.h"
#include "SpellCastMessage.h"
#include "SpellcastingRobes.h"
#include "ActorCombatValues.h"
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

// THORNSWOOD (Thornswood #9063): what lands on a person at Expert, the
// difficulty Thornswood's game is pinned to: fDiffMultHPToPCH, which no
// master sets, so the game's own 1.5. These actors hit themselves, so every
// blow here lands on a person.
// Between two people it is fDiffMultHPByPCH, as on an enemy.
constexpr float kPersonOnPersonMult = 0.75f;
// A Nord person's one-handed blow on a person, with no armour.
constexpr float kNordBlowOnPerson = kNordOneHandedMult * kPersonOnPersonMult;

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
  const auto formula = DamageFormulaWithoutCriticals();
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
  p.SetDamageFormula(
    std::make_unique<TES5DamageFormula>(DamageFormulaWithoutCriticals()));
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

TEST_CASE("A faction's clothes are a robe for its members alone",
          "[SpellcastingRobes]")
{
  constexpr uint32_t starterRobe = 0x10cff1;
  constexpr uint32_t furs = 0xd8d50;
  const std::vector<uint32_t> everybody{ starterRobe };
  const std::vector<uint32_t> members{ furs };
  const SpellcastingRobes::RobesFor member{ &everybody, &members };
  const SpellcastingRobes::RobesFor stranger{ &everybody, nullptr };
  Equipment equipment;
  equipment.inv.entries = { { furs, 1, kExtraWornTrue } };
  CHECK(SpellcastingRobes::HasWornRobe(equipment, member));
  CHECK_FALSE(SpellcastingRobes::HasWornRobe(equipment, stranger));
  equipment.inv.entries = { { starterRobe, 1, kExtraWornTrue } };
  CHECK(SpellcastingRobes::HasWornRobe(equipment, member));

  // Only a change is told on, and a member who leaves is left with nothing.
  WorldState world;
  CHECK(world.SetOwnRobes(0xff000abc, { furs, starterRobe, furs }));
  CHECK_FALSE(world.SetOwnRobes(0xff000abc, { starterRobe, furs }));
  CHECK_FALSE(world.SetOwnRobes(0xff000abd, {}));
  CHECK(world.SetOwnRobes(0xff000abc, {}));
  CHECK(world.SetMemberRobes({ furs }));
  CHECK_FALSE(world.SetMemberRobes({ furs, furs }));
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

  // Thornswood #10547. The apron becomes a faction's own: nobody's robe until
  // the actor is a member, then theirs, and their own game is told each time.
  const auto toldRobes = [&] {
    std::vector<nlohmann::json> told;
    for (const auto& sent : server.Messages()) {
      if (sent.j.value("propName", "") == "spellcastingRobes") {
        told.push_back(sent.j["data"]);
      }
    }
    server.Messages().clear();
    return told;
  };
  server.Messages().clear();
  server.SetMemberRobes({ robe, apron });
  auto rule = server.worldState.GetSpellcastingRobesFor(actorId);
  CHECK_FALSE(SpellcastingRobes::HasWornRobe(equipment, rule));
  CHECK(toldRobes().size() == 1);
  server.SetOwnRobes(actorId, { robe });
  server.SetOwnRobes(actorId, { robe });
  rule = server.worldState.GetSpellcastingRobesFor(actorId);
  CHECK(SpellcastingRobes::HasWornRobe(equipment, rule));
  CHECK_FALSE(SpellcastingRobes::HasWornRobe(
    equipment, server.worldState.GetSpellcastingRobesFor(actorId + 1)));
  CHECK(toldRobes().size() == 1);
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

  const auto formula = DamageFormulaWithoutCriticals();
  // 4, times the Nord person's One-Handed 20, landing on a person.
  REQUIRE(formula.CalculateDamage(ac, ac, hitData) ==
          Catch::Approx(4.4f * kPersonOnPersonMult));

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
  // Thornswood #9063: each worn piece's rating times the wearer's Heavy
  // Armor multiplier, rounded up: a person's goes from 1 to
  // fArmorRatingPCMax 1.4, and the Nord person's Heavy Armor is 15, so 1.06,
  // and each piece is 11. Total for worn armour: 22, from 2 pieces.

  Equipment eq;
  eq.inv.entries.push_back(Inventory::Entry(77382, 1, kExtraWornTrue));
  eq.inv.entries.push_back(Inventory::Entry(77387, 1, kExtraWornTrue));
  eq.inv.entries.push_back(Inventory::Entry(77389, 1, kExtraWornFalse));
  ac.SetEquipment(eq);

  const auto formula = DamageFormulaWithoutCriticals();
  // 22 * 0.12% * 3.6 (kPersonArmourWorth) and fArmorBaseFactor's 3% a
  // piece: 15.504% off. 4 * 1.1 (the skill) * (1 - 0.15504) = 3.717824
  REQUIRE(formula.CalculateDamage(ac, ac, hitData) ==
          Catch::Approx(4.f * 0.84496f * kNordOneHandedMult *
                        kPersonOnPersonMult));

  auto repeatativeEntry = Inventory::Entry(77382, 1, kExtraWornTrue);
  Equipment eq2;

  for (int i = 0; i < 70; i++) {
    eq2.inv.entries.push_back(repeatativeEntry);
  }

  // Total rating for worn armor: 11 * 70 = 770
  ac.SetEquipment(eq2);

  // 770 * 0.12% * 3.6 + 70 * 3% = 542.64%
  // But fMaxArmorRating = 80%
  // 4 * 1.1 * 0.01 * (100 - 80) = 4.4 * 0.2 = 0.88
  REQUIRE(formula.CalculateDamage(ac, ac, hitData) ==
          Catch::Approx(0.8f * kNordOneHandedMult * kPersonOnPersonMult));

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
    const auto formula = DamageFormulaWithoutCriticals();
    REQUIRE(formula.CalculateDamage(ac, ac, hitData) ==
            Catch::Approx(4.0f * kPersonOnPersonMult));
  }

  Appearance appearance;
  appearance.raceId = 0x13745; // KhajiitRace
  ac.SetAppearance(&appearance);
  ac.SetPercentages({ 1, 1, 1 });

  {
    // The race's 10, and Thornswood #8416: the RaceKhajiitClaws ability's
    // +12 UnarmedDamage, which the game adds and the server left out.
    const auto formula = DamageFormulaWithoutCriticals();
    REQUIRE(formula.CalculateDamage(ac, ac, hitData) ==
            Catch::Approx(22.0f * kPersonOnPersonMult));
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

  const auto formula = DamageFormulaWithoutCriticals();
  auto with = [&](std::vector<Inventory::Entry> entries) {
    Equipment eq;
    eq.inv.entries = std::move(entries);
    ac.SetEquipment(eq);
    return formula.CalculateDamage(ac, ac, hitData) / kNordBlowOnPerson;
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

  const auto formula = DamageFormulaWithoutCriticals();

  // 77382 = 0x12e46: Iron Gauntlets, rating = 10
  // 77387 = 0x12e4b: Iron Boots, rating = 10
  Equipment plain;
  plain.inv.entries.push_back(Inventory::Entry(77382, 1, kExtraWornTrue));
  plain.inv.entries.push_back(Inventory::Entry(77387, 1, kExtraWornTrue));
  ac.SetEquipment(plain);
  // Thornswood #9063: each piece times the Nord person's Heavy Armor 1.06,
  // rounded up: 11 + 11 = 22, and 3% for each of the 2 pieces.
  // 4 * (1 - 22 * 0.00432 - 0.06) = 3.37984
  REQUIRE(formula.CalculateDamage(ac, ac, hitData) / kNordBlowOnPerson ==
          Catch::Approx(3.37984f));

  // The gauntlets at 120%: 10 * 1.05 * 1.06 = 11.13, rounded up 12; 23
  // 4 * (1 - 23 * 0.00432 - 0.06) = 3.36256
  Equipment one;
  one.inv.entries.push_back(
    Inventory::Entry(77382, 1, WornNamed("Iron Gauntlets (120%)")));
  one.inv.entries.push_back(Inventory::Entry(77387, 1, kExtraWornTrue));
  ac.SetEquipment(one);
  REQUIRE(formula.CalculateDamage(ac, ac, hitData) / kNordBlowOnPerson ==
          Catch::Approx(3.36256f));

  // Both at 120%: 24 -> 4 * (1 - 24 * 0.00432 - 0.06) = 3.34528
  Equipment both;
  both.inv.entries.push_back(
    Inventory::Entry(77382, 1, WornNamed("Iron Gauntlets (120%)")));
  both.inv.entries.push_back(
    Inventory::Entry(77387, 1, WornNamed("Iron Boots (120%)")));
  ac.SetEquipment(both);
  REQUIRE(formula.CalculateDamage(ac, ac, hitData) / kNordBlowOnPerson ==
          Catch::Approx(3.34528f));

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
  REQUIRE(formula.CalculateDamage(ac, ac, hitData) / kNordBlowOnPerson ==
          Catch::Approx(3.37984f));

  p.DestroyActor(0xff000000);
  DoDisconnect(p, 0);
}

TEST_CASE("THORNSWOOD: a worn piece loses up to 15% as it wears below "
          "100%",
          "[TES5DamageFormula]")
{
  // Thornswood #8611, Patrick's answer on 22 December 2026.
  PartOne& p = GetPartOne();
  DoConnect(p, 0);
  p.CreateActor(0xff000000, { 0, 0, 0 }, 0, 0x3c);
  p.SetUserActor(0, 0xff000000);
  auto& ac = p.worldState.GetFormAt<MpActor>(0xff000000);

  HitData hitData;
  hitData.target = 0x14;
  hitData.aggressor = 0x14;
  hitData.source = 0x0001397E; // iron dagger 4 damage

  const auto formula = DamageFormulaWithoutCriticals();
  auto with = [&](std::vector<Inventory::Entry> entries) {
    Equipment eq;
    eq.inv.entries = std::move(entries);
    ac.SetEquipment(eq);
    return formula.CalculateDamage(ac, ac, hitData) / kNordBlowOnPerson;
  };
  auto dagger = [&](const char* name) {
    return with({ Inventory::Entry(0x1397E, 1, WornNamed(name)) });
  };

  REQUIRE(dagger("Iron Dagger (100%)") == Catch::Approx(4.0f));
  REQUIRE(dagger("Iron Dagger (99%)") == Catch::Approx(3.994f));
  REQUIRE(dagger("Iron Dagger (85%)") == Catch::Approx(3.91f));
  REQUIRE(dagger("Iron Dagger (50%)") == Catch::Approx(3.7f));
  REQUIRE(dagger("Iron Dagger (0%)") == Catch::Approx(3.4f));
  // With its quality: 4 * 1.1 * 0.925 = 4.07
  REQUIRE(dagger("Iron Dagger (Masterwork) (50%)") == Catch::Approx(4.07f));
  // Two of the same dagger, one in each hand: the hit counts as the weaker.
  REQUIRE(
    with({ Inventory::Entry(0x1397E, 1, WornNamed("Iron Dagger (120%)")),
           Inventory::Entry(0x1397E, 1,
                            WornNamed("Iron Dagger (0%)", true)) }) ==
    Catch::Approx(3.4f));

  // Armour: 77382 = 0x12e46 Iron Gauntlets and 77387 = 0x12e4b Iron Boots,
  // rating 10 each, against the same dagger.
  auto gauntlets = [&](const char* name) {
    Equipment eq;
    eq.inv.entries.push_back(Inventory::Entry(77382, 1, WornNamed(name)));
    eq.inv.entries.push_back(Inventory::Entry(77387, 1, kExtraWornTrue));
    ac.SetEquipment(eq);
    hitData.source = 0x0001397E;
    return formula.CalculateDamage(ac, ac, hitData) / kNordBlowOnPerson;
  };
  // Each piece times the Nord person's Heavy Armor 1.06, rounded up
  // (Thornswood #9063), and 3% for each of the 2 pieces.
  // 10 * 0.925 * 1.06 = 9.805 -> 10, and 11 -> 4 * (1 - 21 * 0.00432 - 0.06)
  REQUIRE(gauntlets("Iron Gauntlets (50%)") == Catch::Approx(3.39712f));
  // 10 * 0.85 * 1.06 = 9.01 -> 10, and 11 -> 4 * (1 - 21 * 0.00432 - 0.06)
  REQUIRE(gauntlets("Iron Gauntlets (0%)") == Catch::Approx(3.39712f));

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

  const auto formula = DamageFormulaWithoutCriticals();
  auto with = [&](std::vector<Inventory::Entry> entries) {
    Equipment eq;
    eq.inv.entries = std::move(entries);
    ac.SetEquipment(eq);
    return formula.CalculateDamage(ac, ac, hitData) / kNordBlowOnPerson;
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
  // Crude, and worn to 85%: 4 * 0.9 * (1 - 0.15 * 0.15) = 3.519
  REQUIRE(with({ Inventory::Entry(0x1397E, 1,
                                  WornNamed("Iron Dagger (Crude) (85%)")) }) ==
          Catch::Approx(3.519f));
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

  const auto formula = DamageFormulaWithoutCriticals();
  auto with = [&](const char* gauntlets) {
    Equipment eq;
    // 77382 = 0x12e46: Iron Gauntlets, rating = 10
    // 77387 = 0x12e4b: Iron Boots, rating = 10
    eq.inv.entries.push_back(Inventory::Entry(77382, 1, WornNamed(gauntlets)));
    eq.inv.entries.push_back(Inventory::Entry(77387, 1, kExtraWornTrue));
    ac.SetEquipment(eq);
    return formula.CalculateDamage(ac, ac, hitData) / kNordBlowOnPerson;
  };

  // Each piece times the Nord person's Heavy Armor 1.06, rounded up
  // (Thornswood #9063), the boots 11, and 3% for each of the 2 pieces.
  // 11 * 1.06 = 11.66 -> 12; 23 -> 4 * (1 - 23 * 0.00432 - 0.06) = 3.36256
  REQUIRE(with("Iron Gauntlets (Masterwork)") == Catch::Approx(3.36256f));
  // 9 * 1.06 = 9.54 -> 10; 21 -> 4 * (1 - 21 * 0.00432 - 0.06) = 3.39712
  REQUIRE(with("Iron Gauntlets (Crude)") == Catch::Approx(3.39712f));
  // 10 * 1.05 * 1.1 * 1.06 = 12.24 -> 13; 24 -> 3.34528
  REQUIRE(with("Iron Gauntlets (Masterwork) (120%)") ==
          Catch::Approx(3.34528f));
  // A plain name is the piece as its record has it: 10.6 -> 11; 22.
  REQUIRE(with("Iron Gauntlets") == Catch::Approx(3.37984f));

  p.DestroyActor(0xff000000);
  DoDisconnect(p, 0);
}

// THORNSWOOD (Thornswood #9063): the parts of the game's blow the server
// left out or stood in for: the attack's own multiplier, the bash, the block,
// the sneak attack, the difficulty, an NPC's armour skill and the arrow.
namespace {
constexpr uint32_t kDuelIronDagger = 0x1397e;  // 4 damage, OneHandDagger
constexpr uint32_t kDuelIronShield = 0x12eb6;  // rating 20, heavy, a shield
constexpr uint32_t kDuelHuntingBow = 0x13985;  // 7 damage, Bow
constexpr uint32_t kDuelIronArrow = 0x1397d;   // 8 damage
constexpr uint32_t kDuelIronCuirass = 0x12e49; // rating 25, heavy
constexpr uint32_t kDuelHideBoots = 0x13910;   // rating 5, light
constexpr uint32_t kDuelUnarmed = 0x1f4;
constexpr uint32_t kDuelBandit = 0x39cfd; // EncBandit01TemplateMelee, a Nord
constexpr uint32_t kDuelNordRace = 0x13746;
constexpr uint32_t kDuelBretonRace = 0x13741;

Inventory::Entry DuelWorn(uint32_t baseId, bool left = false)
{
  Inventory::ExtraData extra;
  if (left) {
    extra.wornLeft = true;
  } else {
    extra.worn_ = true;
  }
  return Inventory::Entry(baseId, 1, extra);
}

// Two people of the Player record (Nords: One-Handed 20, Marksman 15,
// Block 20, Heavy Armor 15), the first a user's, and NPCs on demand.
struct DamageDuel
{
  explicit DamageDuel(PartOne& p_)
    : p(p_)
  {
    DoConnect(p, 0);
    p.CreateActor(0xff000d00, { 0, 0, 0 }, 0, 0x3c);
    p.SetUserActor(0, 0xff000d00);
    p.CreateActor(0xff000d01, { 0, 0, 0 }, 0, 0x3c);
    attacker = &p.worldState.GetFormAt<MpActor>(0xff000d00);
    target = &p.worldState.GetFormAt<MpActor>(0xff000d01);
    attacker->SetEquipment(Equipment());
    target->SetEquipment(Equipment());
  }

  ~DamageDuel()
  {
    for (const uint32_t npc : npcs) {
      p.DestroyActor(npc);
    }
    p.DestroyActor(0xff000d00);
    p.DestroyActor(0xff000d01);
    DoDisconnect(p, 0);
  }

  MpActor& Npc(uint32_t formId, uint32_t baseId)
  {
    p.worldState.AddForm(
      std::make_unique<MpActor>(
        LocationalData{ { 0, 0, 0 },
                        { 0, 0, 0 },
                        FormDesc::FromFormId(0x3c, p.worldState.espmFiles) },
        p.CreateFormCallbacks(), baseId),
      formId);
    npcs.push_back(formId);
    auto& npc = p.worldState.GetFormAt<MpActor>(formId);
    npc.SetEquipment(Equipment());
    return npc;
  }

  static void Wear(MpActor& actor, std::vector<Inventory::Entry> entries)
  {
    Equipment eq;
    eq.inv.entries = std::move(entries);
    actor.SetEquipment(eq);
  }

  float Blow(const HitData& hit) const
  {
    return DamageFormulaWithoutCriticals().CalculateDamage(*attacker, *target,
                                                           hit);
  }

  // Thornswood #9089: the blow whose critical roll, 0 to 999, is this one.
  float Blow(const HitData& hit, uint32_t roll) const
  {
    return TES5DamageFormula([roll] { return roll; })
      .CalculateDamage(*attacker, *target, hit);
  }

  // What a critical hit adds to the blow, before the difficulty; 0 when the
  // roll does not make it one.
  float CriticalAdds(const HitData& hit, uint32_t roll) const
  {
    return (Blow(hit, roll) - Blow(hit, kNoCritical)) /
      (attacker->IsCreatedAsPlayer() ? kPersonOnPersonMult : 1.5f);
  }

  static constexpr uint32_t kNoCritical = kNoCriticalRoll;

  PartOne& p;
  MpActor* attacker = nullptr;
  MpActor* target = nullptr;
  std::vector<uint32_t> npcs;
};

HitData DuelHit(uint32_t source, std::optional<std::string> attackEvent = {})
{
  HitData hit;
  hit.source = source;
  hit.attackEvent = std::move(attackEvent);
  return hit;
}
}

TEST_CASE("THORNSWOOD: a blow is multiplied by the attack its race names",
          "[TES5DamageFormula]")
{
  DamageDuel t(GetPartOne());
  DamageDuel::Wear(*t.attacker, { DuelWorn(kDuelIronDagger) });
  // A plain blow on a person: 4, One-Handed 20, Expert.
  const float plain = 4.f * kNordBlowOnPerson;

  REQUIRE(t.Blow(DuelHit(kDuelIronDagger, "attackStart")) ==
          Catch::Approx(plain));

  // The Nord's power attacks are 2, its dual power attack 1.5. The doubling
  // of every power attack is gone: the race's attack is the multiplier.
  auto power = DuelHit(kDuelIronDagger, "attackPowerStartForward");
  power.isPowerAttack = true;
  REQUIRE(t.Blow(power) == Catch::Approx(plain * 2.f));
  power.attackEvent = "ATTACKPOWERSTARTFORWARD";
  REQUIRE(t.Blow(power) == Catch::Approx(plain * 2.f));
  power.attackEvent = "attackPowerStartDualWield";
  REQUIRE(t.Blow(power) == Catch::Approx(plain * 1.5f));

  // A power attack that names no attack, an unknown one or one that is not
  // a power attack: the game's 1 with no attack data.
  power.attackEvent = std::nullopt;
  REQUIRE(t.Blow(power) == Catch::Approx(plain));
  power.attackEvent = "attackStart";
  REQUIRE(t.Blow(power) == Catch::Approx(plain));
  power.attackEvent = "thornswoodNoSuchAttack";
  REQUIRE(t.Blow(power) == Catch::Approx(plain));
}

TEST_CASE("THORNSWOOD: a bash deals the bash's damage, not a punch's",
          "[TES5DamageFormula]")
{
  DamageDuel t(GetPartOne());
  // A person's weapon bash goes from 0.1 to 0.5 of the right hand's weapon
  // with Block: 20 is 0.18. A bash is the race's bashStart, 0.5.
  DamageDuel::Wear(*t.attacker, { DuelWorn(kDuelIronDagger) });
  auto bash = DuelHit(kDuelIronDagger, "bashStart");
  bash.isBashAttack = true;
  REQUIRE(t.Blow(bash) == Catch::Approx(4.f * 0.18f * 0.5f * kPersonOnPersonMult));
  bash.attackEvent = std::nullopt;
  REQUIRE(t.Blow(bash) == Catch::Approx(4.f * 0.18f * kPersonOnPersonMult));
  bash.attackEvent = "bashPowerStart";
  bash.isPowerAttack = true;
  REQUIRE(t.Blow(bash) == Catch::Approx(4.f * 0.18f * 1.5f * kPersonOnPersonMult));

  // A person's shield bash goes from 0.1 to 0.25 of the shield's rating:
  // Block 20 is 0.13.
  DamageDuel::Wear(*t.attacker, { DuelWorn(kDuelIronDagger),
                                  DuelWorn(kDuelIronShield, true) });
  bash.attackEvent = "bashStart";
  bash.isPowerAttack = false;
  REQUIRE(t.Blow(bash) == Catch::Approx(20.f * 0.13f * 0.5f * kPersonOnPersonMult));

  // With nothing in the hands the bash is of 1.
  DamageDuel::Wear(*t.attacker, {});
  bash.source = kDuelUnarmed;
  REQUIRE(t.Blow(bash) == Catch::Approx(0.18f * 0.5f * kPersonOnPersonMult));
}

TEST_CASE("THORNSWOOD: a block takes its part of the blow by the blocker's "
          "skill and shield",
          "[TES5DamageFormula]")
{
  DamageDuel t(GetPartOne());
  DamageDuel::Wear(*t.attacker, { DuelWorn(kDuelIronDagger) });
  auto hit = DuelHit(kDuelIronDagger);
  hit.isHitBlocked = true;

  // Block 20: k = 1 + 1.5 * 0.2 = 1.3. With a weapon:
  // 1.3 * 4 (the attacker's weapon) * 0.2% + 0.3 = 0.3104 blocked.
  REQUIRE(t.Blow(hit) == Catch::Approx(4.4f * 0.6896f * kPersonOnPersonMult));

  // With the iron shield: 1.3 * 20 * 0.2% + 0.45 = 0.502 blocked. The
  // shield is armour too: 20 * 1.06 = 21.2, rounded up 22, and 3%:
  // 1 - 0.0264 - 0.03 = 0.87496.
  DamageDuel::Wear(*t.target, { DuelWorn(kDuelIronShield, true) });
  REQUIRE(t.Blow(hit) == Catch::Approx(4.4f * 0.87496f * 0.498f * kPersonOnPersonMult));

  // A power attack is blocked 0.66 as well.
  hit.isPowerAttack = true;
  hit.attackEvent = "attackPowerStartForward";
  REQUIRE(t.Blow(hit) ==
          Catch::Approx(4.4f * 2.f * 0.87496f * (1.f - 0.502f * 0.66f) *
                        kPersonOnPersonMult));

  // No block takes more than fPlayerMaxResistance, 85%.
  hit.isPowerAttack = false;
  hit.attackEvent = std::nullopt;
  t.target->SetGamemodeValueAdds(
    ActorCombatValues::AddsFromNames({ { "ShieldPerks", 100 } }));
  REQUIRE(t.Blow(hit) == Catch::Approx(4.4f * 0.87496f * 0.15f * kPersonOnPersonMult));
  t.target->SetGamemodeValueAdds({});

  // An arrow is blocked only by a shield. Bow 7 and arrow 8, Marksman 15.
  DamageDuel::Wear(*t.target, {});
  DamageDuel::Wear(*t.attacker,
                   { DuelWorn(kDuelHuntingBow), DuelWorn(kDuelIronArrow) });
  auto shot = DuelHit(kDuelHuntingBow);
  shot.isHitBlocked = true;
  REQUIRE(t.Blow(shot) == Catch::Approx(15.f * 1.075f * kPersonOnPersonMult));
}

TEST_CASE("THORNSWOOD: a person's sneak attack is multiplied by its weapon",
          "[TES5DamageFormula]")
{
  DamageDuel t(GetPartOne());
  DamageDuel::Wear(*t.attacker, { DuelWorn(kDuelIronDagger) });
  auto hit = DuelHit(kDuelIronDagger);
  hit.isSneakAttack = true;

  // Not sneaking: the game's hit says sneak attack only while the attacker
  // sneaks, and the server holds it to that.
  REQUIRE(t.Blow(hit) == Catch::Approx(4.f * kNordBlowOnPerson));

  t.attacker->SetAnimationVariableBool(
    AnimationVariableBool::kVariable_IsSneaking, true);
  // A dagger 3.
  REQUIRE(t.Blow(hit) == Catch::Approx(4.f * kNordBlowOnPerson * 3.f));
  struct RestoreRules {
    WorldState& world;
    WorldState::CombatRuleOverrides previous;
    ~RestoreRules() { world.SetCombatRuleOverrides(previous); }
  } restore{*t.attacker->GetParent(), t.attacker->GetParent()->GetCombatRuleOverrides()};
  restore.world.SetCombatRuleOverrides({100.f, 100.f, 100.f, 50.f});
  REQUIRE(t.Blow(hit) == Catch::Approx(4.f * kNordBlowOnPerson * 3.f * 0.5f));
  hit.isSneakAttack = false;
  REQUIRE(t.Blow(hit) == Catch::Approx(4.f * kNordBlowOnPerson));
  hit.isSneakAttack = true;
  restore.world.SetCombatRuleOverrides({});
  t.attacker->SetPropertyValueDump("thornswoodCharacter", R"({"unlocks":{}})", false, false);
  REQUIRE(t.Blow(hit) == Catch::Approx(4.f * kNordBlowOnPerson));
  t.attacker->SetPropertyValueDump("thornswoodCharacter", R"({"unlocks":{"sneak":2}})", false, false);
  REQUIRE(t.Blow(hit) == Catch::Approx(4.f * kNordBlowOnPerson * 3.f));
  hit.isSneakAttack = false;
  REQUIRE(t.Blow(hit) == Catch::Approx(4.f * kNordBlowOnPerson));

  // A bow 2, of the bow's and the arrow's damage.
  DamageDuel::Wear(*t.attacker,
                   { DuelWorn(kDuelHuntingBow), DuelWorn(kDuelIronArrow) });
  auto shot = DuelHit(kDuelHuntingBow);
  shot.isSneakAttack = true;
  REQUIRE(t.Blow(shot) == Catch::Approx(15.f * 1.075f * 2.f * kPersonOnPersonMult));

  // A punch 2.
  DamageDuel::Wear(*t.attacker, {});
  auto punch = DuelHit(kDuelUnarmed);
  punch.isSneakAttack = true;
  REQUIRE(t.Blow(punch) == Catch::Approx(4.f * 2.f * kPersonOnPersonMult));

  // An NPC's blow is never a sneak attack in the game.
  auto& bandit = t.Npc(0xff000d10, kDuelBandit);
  bandit.SetAnimationVariableBool(AnimationVariableBool::kVariable_IsSneaking,
                                  true);
  hit.isSneakAttack = true;
  REQUIRE(
    DamageFormulaWithoutCriticals().CalculateDamage(bandit, *t.target, hit) ==
    Catch::Approx(4.f * 1.4f * 0.5f * 1.5f));
}

TEST_CASE("THORNSWOOD: the difficulty takes a person's blows on an NPC down "
          "and an NPC's on a person up",
          "[TES5DamageFormula]")
{
  DamageDuel t(GetPartOne());
  auto& bandit = t.Npc(0xff000d10, kDuelBandit);
  const auto hit = DuelHit(kDuelIronDagger);

  // Expert: fDiffMultHPByPCH 0.75 on the NPC, fDiffMultHPToPCH 1.5 on the
  // person. The bandit's own blow: One-Handed 20 from 1 to 3 (1.4) and its
  // crNerfDamage05 0.5.
  REQUIRE(DamageFormulaWithoutCriticals().CalculateDamage(
            *t.attacker, bandit, hit) == Catch::Approx(4.4f * 0.75f));
  REQUIRE(
    DamageFormulaWithoutCriticals().CalculateDamage(bandit, *t.target, hit) ==
    Catch::Approx(4.f * 1.4f * 0.5f * 1.5f));

  // An NPC's armour skill goes from 1 to fArmorRatingMax 2.5: the bandit's
  // Heavy Armor 15 makes the cuirass's 25 30.625, rounded up 31; its Light
  // Armor 20 makes the boots' 5 6.5, rounded up 7. 38 * 0.12% and 3% for
  // each of the 2 pieces: 10.56% off.
  DamageDuel::Wear(bandit, { DuelWorn(kDuelIronCuirass),
                             DuelWorn(kDuelHideBoots) });
  REQUIRE(DamageFormulaWithoutCriticals().CalculateDamage(*t.attacker, bandit,
                                                          hit) ==
          Catch::Approx(4.4f * 0.75f * 0.8944f));
}

TEST_CASE("THORNSWOOD: a shot adds its arrow's damage to the bow's",
          "[TES5DamageFormula]")
{
  DamageDuel t(GetPartOne());
  const auto shot = DuelHit(kDuelHuntingBow);
  // Marksman 15: 1.075.
  DamageDuel::Wear(*t.attacker,
                   { DuelWorn(kDuelHuntingBow), DuelWorn(kDuelIronArrow) });
  REQUIRE(t.Blow(shot) == Catch::Approx((7.f + 8.f) * 1.075f * kPersonOnPersonMult));
  DamageDuel::Wear(*t.attacker, { DuelWorn(kDuelHuntingBow) });
  REQUIRE(t.Blow(shot) == Catch::Approx(7.f * 1.075f * kPersonOnPersonMult));
}

TEST_CASE("THORNSWOOD: game settings read from the load order, the last "
          "plugin's winning",
          "[TES5DamageFormula]")
{
  PartOne& p = GetPartOne();
  REQUIRE(p.worldState.GetGameSetting("fMaxArmorRating", 0.f) == 80.f);
  REQUIRE(p.worldState.GetGameSetting("FMAXARMORRATING", 0.f) == 80.f);
  // Update.esm's own.
  REQUIRE(p.worldState.GetGameSetting("fDiffMultHPToPCL", 0.f) == 3.f);
  // Set by no plugin: the game's own value, given by the caller.
  REQUIRE(p.worldState.GetGameSetting("fThornswoodNoSuchSetting", 7.f) ==
          7.f);
}

TEST_CASE("THORNSWOOD: a race's attacks and an actor's size read from its "
          "records",
          "[TES5DamageFormula]")
{
  DamageDuel t(GetPartOne());
  const auto attacks =
    ActorCombatValues::RaceAttacks(t.p.worldState, kDuelNordRace);
  auto find = [&](const std::string& event) {
    const auto it =
      std::find_if(attacks.begin(), attacks.end(),
                   [&](const auto& attack) { return attack.event == event; });
    REQUIRE(it != attacks.end());
    return *it;
  };
  using Race = espm::RACE::Data;
  const auto power = find("attackPowerStartForward");
  REQUIRE(power.damageMult == 2.f);
  REQUIRE((power.flags & Race::kAttackPower) != 0);
  REQUIRE(!ActorCombatValues::AttackSwingsHand(power, 0));
  REQUIRE(ActorCombatValues::AttackSwingsHand(power, 1));
  REQUIRE(find("bashStart").damageMult == 0.5f);
  const auto left = find("attackStartLeftHand");
  REQUIRE(ActorCombatValues::AttackSwingsHand(left, 0));
  REQUIRE(!ActorCombatValues::AttackSwingsHand(left, 1));
  const auto dual = find("attackStartDualWield");
  REQUIRE(ActorCombatValues::AttackSwingsHand(dual, 0));
  REQUIRE(ActorCombatValues::AttackSwingsHand(dual, 1));

  // A Nord man is 1.03 tall; a Breton woman 0.95.
  REQUIRE(ActorCombatValues::Scale(*t.attacker) == Catch::Approx(1.03f));
  Appearance appearance;
  appearance.raceId = kDuelBretonRace;
  appearance.isFemale = true;
  t.attacker->SetAppearance(&appearance);
  REQUIRE(ActorCombatValues::Scale(*t.attacker) == Catch::Approx(0.95f));
  // A blow is multiplied by the reference's own scale only, which a person
  // does not have.
  REQUIRE(ActorCombatValues::ReferenceScale(*t.attacker) == 1.f);
}

// THORNSWOOD (the Server Mechanics package's equipment panel): a weapon's or
// an arrow's base damage set at run time is the one a blow reads; the
// plugin's is read again once the set is cleared.
TEST_CASE("THORNSWOOD: an equipment override replaces a bow's and an "
          "arrow's base damage",
          "[TES5DamageFormula][MechanicsPackage]")
{
  DamageDuel t(GetPartOne());
  auto& overrides = t.p.worldState.equipmentBaseOverrides;
  struct Clear
  {
    EquipmentBaseOverrides& o;
    ~Clear() { o.Replace({}, {}); }
  } clear{ overrides };
  const auto shot = DuelHit(kDuelHuntingBow);
  DamageDuel::Wear(*t.attacker,
                   { DuelWorn(kDuelHuntingBow), DuelWorn(kDuelIronArrow) });
  overrides.Replace({ { kDuelHuntingBow, 20.f } }, { { kDuelIronArrow, 4.f } });
  REQUIRE(t.Blow(shot) == Catch::Approx((20.f + 4.f) * 1.075f * kPersonOnPersonMult));
  overrides.Replace({}, {});
  REQUIRE(t.Blow(shot) == Catch::Approx((7.f + 8.f) * 1.075f * kPersonOnPersonMult));
  // A set with one bad value is refused whole and leaves the last one.
  overrides.Replace({ { kDuelHuntingBow, 9.f } });
  REQUIRE_THROWS(overrides.Replace({ { kDuelHuntingBow, 1.5f } }));
  REQUIRE(overrides.WeaponDamage(kDuelHuntingBow) == 9.f);
}

// THORNSWOOD (Thornswood #9089): critical hits, the attack's type and a
// weapon's resistance.
namespace {
constexpr uint32_t kCritIronSword = 0x12eb7;      // critical 3, chance times 0
constexpr uint32_t kCritIronGreatsword = 0x1359d; // critical 7
constexpr uint32_t kCritIrileth = 0x13bb8;        // Bladesman, first rank
constexpr uint32_t kCritMjoll = 0x1336b;          // Deep Wounds, first rank
constexpr uint32_t kCritDrahff = 0x95f7e;         // Critical Shot, first rank
constexpr uint32_t kCritRalis = 0x40179c7;        // Bladesman, second rank
constexpr uint32_t kCritEbonyWarrior = 0x40285c3; // and Critical Charge
constexpr uint32_t kTypeBrynjolf = 0x1b07d;       // Savage Strike
constexpr uint32_t kTypeSeverin = 0x4018284;      // Dual Savagery

HitData PowerHit(uint32_t source, const char* attackEvent)
{
  HitData hit = DuelHit(source, attackEvent);
  hit.isPowerAttack = true;
  return hit;
}

// A plugin with one weapon, 10 damage, a critical of 4, which the target's
// Poison Resist resists: no weapon in the masters names such a value.
std::string PluginWithResistedWeapon()
{
  auto number = [](auto v) {
    return std::string(reinterpret_cast<const char*>(&v), sizeof(v));
  };
  auto field = [&](const char* type, const std::string& data) {
    return std::string(type, 4) + number(static_cast<uint16_t>(data.size())) +
      data;
  };
  auto record = [&](const char* type, uint32_t id, const std::string& fields) {
    return std::string(type, 4) +
      number(static_cast<uint32_t>(fields.size())) + number(uint32_t(0)) +
      number(id) + number(uint32_t(0)) + number(uint16_t(44)) +
      number(uint16_t(0)) + fields;
  };
  std::string dnam(100, '\0');
  dnam[0] = static_cast<char>(espm::WEAP::AnimType::OneHandDagger);
  dnam.replace(0x58, 4,
               number(static_cast<int32_t>(espm::ActorValue::PoisonResist)));
  std::string crdt(24, '\0');
  crdt.replace(0, 2, number(uint16_t(4)));
  crdt.replace(4, 4, number(1.f));
  const std::string weapon = record(
    "WEAP", 0x01000800,
    field("EDID", std::string("ResistedDagger") + '\0') +
      field("DATA", number(int32_t(1)) + number(1.f) + number(int16_t(10))) +
      field("DNAM", dnam) + field("CRDT", crdt));
  return record("TES4", 0,
                field("HEDR",
                      number(1.7f) + number(uint32_t(1)) +
                        number(uint32_t(0x801))) +
                  field("MAST", std::string("Skyrim.esm") + '\0') +
                  field("DATA", std::string(8, '\0'))) +
    std::string("GRUP") + number(static_cast<uint32_t>(24 + weapon.size())) +
    std::string("WEAP") + std::string(12, '\0') + weapon;
}
}

TEST_CASE("THORNSWOOD: a perk's chance makes a weapon's blow critical",
          "[TES5DamageFormula][espm][9089]")
{
  DamageDuel t(GetPartOne());
  auto strikes = [&](uint32_t formId, uint32_t baseId, uint32_t weapon) {
    t.attacker = &t.Npc(formId, baseId);
    DamageDuel::Wear(*t.attacker, { DuelWorn(weapon) });
    return DuelHit(weapon, "attackStart");
  };

  // Bladesman: 10% with a sword, though an iron sword's own chance is 0, and
  // the sword's 3 is added.
  auto hit = strikes(0xff000d10, kCritIrileth, kCritIronSword);
  REQUIRE(t.CriticalAdds(hit, 0) == Catch::Approx(3.f));
  REQUIRE(t.CriticalAdds(hit, 99) == Catch::Approx(3.f));
  REQUIRE(t.CriticalAdds(hit, 100) == 0.f);
  // Not with a dagger.
  DamageDuel::Wear(*t.attacker, { DuelWorn(kDuelIronDagger) });
  REQUIRE(t.CriticalAdds(DuelHit(kDuelIronDagger, "attackStart"), 0) == 0.f);

  // Its second rank: 15%, and the critical is a quarter bigger.
  hit = strikes(0xff000d11, kCritRalis, kCritIronSword);
  REQUIRE(t.CriticalAdds(hit, 149) == Catch::Approx(3.75f));
  REQUIRE(t.CriticalAdds(hit, 150) == 0.f);

  // Deep Wounds with a greatsword.
  hit = strikes(0xff000d12, kCritMjoll, kCritIronGreatsword);
  REQUIRE(t.CriticalAdds(hit, 99) == Catch::Approx(7.f));
  REQUIRE(t.CriticalAdds(hit, 100) == 0.f);

  // Critical Shot with a bow: the bow's 3.
  t.attacker = &t.Npc(0xff000d13, kCritDrahff);
  DamageDuel::Wear(*t.attacker,
                   { DuelWorn(kDuelHuntingBow), DuelWorn(kDuelIronArrow) });
  REQUIRE(t.CriticalAdds(DuelHit(kDuelHuntingBow), 99) == Catch::Approx(3.f));
  REQUIRE(t.CriticalAdds(DuelHit(kDuelHuntingBow), 100) == 0.f);
}

TEST_CASE("THORNSWOOD: CritChance counts a fifth with a weapon, whole with "
          "fists",
          "[TES5DamageFormula][espm][9089]")
{
  DamageDuel t(GetPartOne());
  DamageDuel::Wear(*t.attacker, { DuelWorn(kDuelIronDagger) });
  const auto dagger = DuelHit(kDuelIronDagger, "attackStart");
  // Nobody starts with any.
  REQUIRE(t.CriticalAdds(dagger, 0) == 0.f);

  using espm::ActorValue;
  t.attacker->SetGamemodeValueAdds({ { ActorValue::CritChance, 50.f } });
  REQUIRE(t.CriticalAdds(dagger, 99) == Catch::Approx(2.f));
  REQUIRE(t.CriticalAdds(dagger, 100) == 0.f);

  // An iron sword takes none of it.
  DamageDuel::Wear(*t.attacker, { DuelWorn(kCritIronSword) });
  REQUIRE(t.CriticalAdds(DuelHit(kCritIronSword, "attackStart"), 0) == 0.f);

  // With fists it is 50%, and the blow counts twice.
  DamageDuel::Wear(*t.attacker, {});
  const auto punch = DuelHit(kDuelUnarmed, "attackStart");
  const float plain = t.Blow(punch, DamageDuel::kNoCritical);
  REQUIRE(plain > 0.f);
  REQUIRE(t.Blow(punch, 499) == Catch::Approx(plain * 2.f));
  REQUIRE(t.Blow(punch, 500) == Catch::Approx(plain));

  // A bash is never critical.
  auto bash = DuelHit(kDuelUnarmed, "bashStart");
  bash.isBashAttack = true;
  REQUIRE(t.CriticalAdds(bash, 0) == 0.f);

  // What it adds goes through AttackDamageMult and the armour like the blow.
  DamageDuel::Wear(*t.attacker, { DuelWorn(kDuelIronDagger) });
  t.attacker->SetGamemodeValueAdds({ { ActorValue::CritChance, 50.f },
                                     { ActorValue::AttackDamageMult, 1.f } });
  t.target->SetGamemodeValueAdds({ { ActorValue::DamageResist, 100.f } });
  REQUIRE(t.CriticalAdds(dagger, 0) == Catch::Approx(2.f * 2.f * 0.88f));
  t.attacker->SetGamemodeValueAdds({});
  t.target->SetGamemodeValueAdds({});
}

// Decided by Patrick, 28 Dec 2026: Skyrim's own rule with its three Mage Armor
// perks, for everybody.
TEST_CASE("THORNSWOOD: an armour spell is three times as strong on a person "
          "who wears no armour",
          "[TES5DamageFormula][espm][armourSpell]")
{
  constexpr uint32_t kOakfleshEffect = 0x51b15;   // ArmorFFSelf0
  constexpr uint32_t kDragonhideEffect = 0xcdb75; // ArmorFFSelf100
  constexpr uint32_t kMonkRobes = 0x10cff1;       // clothing
  DamageDuel t(GetPartOne());
  DamageDuel::Wear(*t.attacker, { DuelWorn(kDuelIronDagger) });
  const auto dagger = DuelHit(kDuelIronDagger, "attackStart");
  const auto blow = [&] { return t.Blow(dagger, DamageDuel::kNoCritical); };
  const auto put = [&](uint32_t effectId, float magnitude) {
    espm::Effects::Effect effect;
    effect.effectId = effectId;
    effect.magnitude = magnitude;
    effect.duration = 60;
    t.target->ApplyMagicEffect(effect);
  };
  const float bare = blow();
  REQUIRE(bare > 0.f);
  DamageDuel::Wear(*t.target, { DuelWorn(kDuelHideBoots) });
  const float boots = blow() / bare;
  DamageDuel::Wear(*t.target, { DuelWorn(kDuelIronShield) });
  const float shield = blow() / bare;
  REQUIRE(boots < 1.f);
  REQUIRE(shield < 1.f);

  // 40 points: 3 times 40 * 0.12% in nothing and in robes, and 40 * 0.12%
  // over a piece of armour or a shield. It follows what is worn.
  DamageDuel::Wear(*t.target, {});
  put(kOakfleshEffect, 40.f);
  REQUIRE(blow() / bare == Catch::Approx(1.f - 0.144f));
  DamageDuel::Wear(*t.target, { DuelWorn(kMonkRobes) });
  REQUIRE(blow() / bare == Catch::Approx(1.f - 0.144f));
  DamageDuel::Wear(*t.target, { DuelWorn(kDuelHideBoots) });
  REQUIRE(blow() / bare == Catch::Approx(boots - 0.048f));
  DamageDuel::Wear(*t.target, { DuelWorn(kDuelIronShield) });
  REQUIRE(blow() / bare == Catch::Approx(shield - 0.048f));
  DamageDuel::Wear(*t.target, {});
  REQUIRE(blow() / bare == Catch::Approx(1.f - 0.144f));

  // Only the spell: the skill tree's Resilience counts once.
  t.target->SetGamemodeValueAdds(
    { { espm::ActorValue::DamageResist, 100.f } });
  REQUIRE(blow() / bare == Catch::Approx(1.f - 0.144f - 0.12f));
  t.target->SetGamemodeValueAdds({});

  // Dragonhide stops the most anything can.
  t.target->EndHeldValueChangesLike(espm::ActorValue::DamageResist, false,
                                    kOakfleshEffect, {});
  put(kDragonhideEffect, 400.f);
  REQUIRE(blow() / bare == Catch::Approx(0.2f));

  // An NPC's own record says whether it has the perks.
  t.target = &t.Npc(0xff000d21, kDuelBandit);
  const float npc = blow();
  put(kOakfleshEffect, 40.f);
  REQUIRE(blow() / npc == Catch::Approx(1.f - 0.048f));
}

TEST_CASE("THORNSWOOD: a perk on an attack's type counts for that attack",
          "[TES5DamageFormula][espm][9089]")
{
  DamageDuel t(GetPartOne());
  const auto none = DamageDuel::kNoCritical;

  // Savage Strike: a standing power attack a quarter harder, no other.
  t.attacker = &t.Npc(0xff000d20, kTypeBrynjolf);
  DamageDuel::Wear(*t.attacker, { DuelWorn(kCritIronSword) });
  auto power = [](const char* attackEvent) {
    return PowerHit(kCritIronSword, attackEvent);
  };
  const float side = t.Blow(power("attackPowerStartLeft"), none);
  REQUIRE(side > 0.f);
  REQUIRE(t.Blow(power("attackPowerStartForward"), none) ==
          Catch::Approx(side));
  REQUIRE(t.Blow(power("attackPowerStartInPlace"), none) ==
          Catch::Approx(side * 1.25f));
  // One that names no attack has no type and the game's multiplier of 1.
  auto unnamed = power("");
  unnamed.attackEvent = std::nullopt;
  REQUIRE(t.Blow(unnamed, none) == Catch::Approx(side * 0.5f));

  // Dual Savagery: with a weapon in each hand, a forward power attack or the
  // dual one (a standing type, itself times 1.5) half as hard again.
  t.attacker = &t.Npc(0xff000d21, kTypeSeverin);
  DamageDuel::Wear(
    *t.attacker, { DuelWorn(kCritIronSword), DuelWorn(kCritIronSword, true) });
  const float dualSide = t.Blow(power("attackPowerStartLeft"), none);
  REQUIRE(t.Blow(power("attackPowerStartForward"), none) ==
          Catch::Approx(dualSide * 1.5f));
  REQUIRE(t.Blow(power("attackPowerStartDualWield"), none) ==
          Catch::Approx(dualSide * 1.5f * 0.75f));

  // Critical Charge: a forward power attack out of a sprint is always
  // critical, for twice the damage, on top of Bladesman's third rank (20%,
  // half as much again).
  t.attacker = &t.Npc(0xff000d22, kCritEbonyWarrior);
  DamageDuel::Wear(*t.attacker, { DuelWorn(kCritIronSword) });
  const auto charge = power("attackPowerStartForward");
  REQUIRE(t.CriticalAdds(charge, 199) == Catch::Approx(4.5f));
  REQUIRE(t.CriticalAdds(charge, 200) == 0.f);
  t.attacker->SetAnimationVariableBool(
    AnimationVariableBool::kVariable_IsSprinting, true);
  REQUIRE(t.CriticalAdds(charge, 999) == Catch::Approx(9.f));
  REQUIRE(t.CriticalAdds(power("attackPowerStartLeft"), 200) == 0.f);
}

TEST_CASE("THORNSWOOD: BlockMod raises what a block stops",
          "[TES5DamageFormula][espm][9089]")
{
  DamageDuel t(GetPartOne());
  DamageDuel::Wear(*t.attacker, { DuelWorn(kDuelIronDagger) });
  auto hit = DuelHit(kDuelIronDagger);
  hit.isHitBlocked = true;
  t.target->SetIsBlockActive(true);
  // Block 20 with bare hands stops 0.3104 of an iron dagger's blow.
  REQUIRE(t.Blow(hit) == Catch::Approx(4.4f * (1.f - 0.3104f) * kPersonOnPersonMult));
  t.target->SetGamemodeValueAdds({ { espm::ActorValue::BlockMod, 25.f } });
  REQUIRE(t.Blow(hit) == Catch::Approx(4.4f * (1.f - 0.3104f * 1.25f) * kPersonOnPersonMult));
  t.target->SetGamemodeValueAdds({});
  t.target->SetIsBlockActive(false);
}

TEST_CASE("THORNSWOOD: the value a weapon names resists its blow",
          "[TES5DamageFormula][espm][9089]")
{
  namespace fs = std::filesystem;
  const fs::path dir =
    fs::temp_directory_path() / "thornswood-resisted-weapon-9089";
  fs::create_directories(dir);
  const fs::path plugin = dir / "Resisted.esp";
  {
    std::ofstream f(plugin, std::ios::binary);
    f << PluginWithResistedWeapon();
  }
  {
    espm::Loader loader(
      std::vector<fs::path>{ fs::path(GetDataDir()) / "Skyrim.esm", plugin });
    PartOne p;
    p.AttachEspm(&loader);
    DamageDuel t(p);
    constexpr uint32_t kResisted = 0x01000800;
    DamageDuel::Wear(*t.attacker, { DuelWorn(kResisted) });
    const auto hit = DuelHit(kResisted, "attackStart");
    using espm::ActorValue;
    auto resisting = [&](float percent) {
      t.target->SetGamemodeValueAdds(
        { { ActorValue::PoisonResist, percent } });
      return t.Blow(hit, DamageDuel::kNoCritical);
    };

    const float plain = resisting(0.f);
    REQUIRE(plain == Catch::Approx(10.f * kNordBlowOnPerson));
    REQUIRE(resisting(40.f) == Catch::Approx(plain * 0.6f));
    // All of it at 100 and past it; a weakness adds nothing.
    REQUIRE(resisting(150.f) == Catch::Approx(0.f).margin(1e-4));
    REQUIRE(resisting(-50.f) == Catch::Approx(plain));
    // Another value does not.
    t.target->SetGamemodeValueAdds({ { ActorValue::FireResist, 40.f } });
    REQUIRE(t.Blow(hit, DamageDuel::kNoCritical) == Catch::Approx(plain));

    // Its critical is resisted with it.
    t.attacker->SetGamemodeValueAdds({ { ActorValue::CritChance, 500.f } });
    t.target->SetGamemodeValueAdds({ { ActorValue::PoisonResist, 50.f } });
    REQUIRE(t.CriticalAdds(hit, 0) == Catch::Approx(2.f));
  }
  fs::remove_all(dir);
}
