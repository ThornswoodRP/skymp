#include "TestUtils.hpp"
#include <catch2/catch_all.hpp>

#include "HitData.h"
#include "formulas/TES5DamageFormula.h"

// THORNSWOOD (Thornswood #4707). A name typed at the enchanting table could
// claim a condition or a quality tier. Thornswood reads both off the end of
// a piece's name, "Iron Dagger (Masterwork) (85%)", and the damage formula
// read them off the equipment record, which kept whatever name the game
// reported. Now each entry of a report is named as the pack names that
// record (Equipment::TakeNamesFromPack, used by OnUpdateEquipment).
namespace {
constexpr uint32_t kTypedNameDagger = 0x1397E; // Iron Dagger, 4 damage
constexpr uint32_t kTypedNameEnchantment = 0xff800123;

Inventory::Entry TypedNameStack(
  std::optional<std::string> name,
  std::optional<uint32_t> enchantmentId = std::nullopt, bool worn = false)
{
  Inventory::ExtraData extra;
  extra.name = std::move(name);
  extra.enchantmentId = enchantmentId;
  if (worn) {
    extra.worn_ = true;
  }
  return Inventory::Entry(kTypedNameDagger, 1, extra);
}

Inventory TypedNamePack(std::vector<Inventory::Entry> entries)
{
  Inventory pack;
  pack.entries = std::move(entries);
  return pack;
}

Equipment TypedNameReport(Inventory::Entry entry)
{
  Equipment eq;
  eq.inv.entries.push_back(std::move(entry));
  return eq;
}
}

TEST_CASE("THORNSWOOD #4707: a reported name the pack has no stack by takes "
          "the pack's name",
          "[Equipment]")
{
  // The enchanting table's own case: a plain dagger, enchanted and named.
  {
    auto eq = TypedNameReport(TypedNameStack("Iron Dagger (Masterwork) (120%)",
                                             kTypedNameEnchantment, true));
    REQUIRE(eq.TakeNamesFromPack(
      TypedNamePack({ TypedNameStack(std::nullopt, kTypedNameEnchantment),
                      TypedNameStack("Iron Dagger (Crude)") }),
      Inventory()));
    REQUIRE(eq.inv.entries[0].name == std::nullopt);
    REQUIRE(eq.inv.entries[0].GetWorn() == Inventory::Worn::Right);
  }
  // A worn piece the pack really holds as masterwork keeps its own name and
  // condition, not the one claimed.
  {
    auto eq = TypedNameReport(
      TypedNameStack("Iron Dagger (Masterwork) (120%)", std::nullopt, true));
    REQUIRE(eq.TakeNamesFromPack(
      TypedNamePack({ TypedNameStack("Iron Dagger (Masterwork) (85%)") }),
      Inventory()));
    REQUIRE(eq.inv.entries[0].name == "Iron Dagger (Masterwork) (85%)");
  }
}

TEST_CASE("THORNSWOOD #4707: a name the pack has a stack by is kept",
          "[Equipment]")
{
  auto eq = TypedNameReport(
    TypedNameStack("Iron Dagger (Masterwork)", std::nullopt, true));
  REQUIRE_FALSE(eq.TakeNamesFromPack(
    TypedNamePack({ TypedNameStack(std::nullopt),
                    TypedNameStack("Iron Dagger (Masterwork)") }),
    Inventory()));
  REQUIRE(eq.inv.entries[0].name == "Iron Dagger (Masterwork)");

  auto plain =
    TypedNameReport(TypedNameStack(std::nullopt, std::nullopt, true));
  REQUIRE_FALSE(plain.TakeNamesFromPack(
    TypedNamePack({ TypedNameStack(std::nullopt),
                    TypedNameStack("Iron Dagger (Masterwork)") }),
    Inventory()));
  REQUIRE(plain.inv.entries[0].name == std::nullopt);
}

TEST_CASE("THORNSWOOD #4707: a typed name matching another stack is not "
          "taken when the enchantment says which stack it is",
          "[Equipment]")
{
  // The real masterwork dagger is not enchanted; the enchanted one is plain.
  auto eq = TypedNameReport(
    TypedNameStack("Iron Dagger (Masterwork)", kTypedNameEnchantment, true));
  REQUIRE(eq.TakeNamesFromPack(
    TypedNamePack({ TypedNameStack("Iron Dagger (Masterwork)"),
                    TypedNameStack(std::nullopt, kTypedNameEnchantment) }),
    Inventory()));
  REQUIRE(eq.inv.entries[0].name == std::nullopt);
}

TEST_CASE("THORNSWOOD #4707: a report that crossed a rename takes the "
          "record's name",
          "[Equipment]")
{
  // Two daggers; the worn one went from 86% to 85% on the server while the
  // game's report still said 86%. The record was renamed in the same step.
  auto eq =
    TypedNameReport(TypedNameStack("Iron Dagger (86%)", std::nullopt, true));
  Inventory record =
    TypedNamePack({ TypedNameStack("Iron Dagger (85%)", std::nullopt, true),
                    TypedNameStack("Iron Dagger") });
  REQUIRE(
    eq.TakeNamesFromPack(TypedNamePack({ TypedNameStack("Iron Dagger (85%)"),
                                         TypedNameStack("Iron Dagger") }),
                         record));
  REQUIRE(eq.inv.entries[0].name == "Iron Dagger (85%)");
}

TEST_CASE("THORNSWOOD #4707: with nothing to go by, the plain stack's name",
          "[Equipment]")
{
  auto eq = TypedNameReport(
    TypedNameStack("Iron Dagger (Masterwork)", std::nullopt, true));
  REQUIRE(
    eq.TakeNamesFromPack(TypedNamePack({ TypedNameStack("Iron Dagger (Crude)"),
                                         TypedNameStack(std::nullopt) }),
                         Inventory()));
  REQUIRE(eq.inv.entries[0].name == std::nullopt);

  auto noPlain = TypedNameReport(
    TypedNameStack("Iron Dagger (Masterwork)", std::nullopt, true));
  REQUIRE(noPlain.TakeNamesFromPack(
    TypedNamePack({ TypedNameStack("Iron Dagger (Crude)"),
                    TypedNameStack("Iron Dagger (90%)") }),
    Inventory()));
  REQUIRE(noPlain.inv.entries[0].name == "Iron Dagger (Crude)");
}

TEST_CASE("THORNSWOOD #4707: a record the pack does not hold is left alone",
          "[Equipment]")
{
  Inventory::ExtraData extra;
  extra.name = "Iron Sword (Masterwork)";
  extra.worn_ = true;
  Equipment eq;
  eq.inv.entries.push_back(Inventory::Entry(0x12EB7, 1, extra));
  REQUIRE_FALSE(eq.TakeNamesFromPack(
    TypedNamePack({ TypedNameStack(std::nullopt) }), Inventory()));
  REQUIRE(eq.inv.entries[0].name == "Iron Sword (Masterwork)");
}

PartOne& GetPartOne();

TEST_CASE("THORNSWOOD #4707: a dagger named (Masterwork) (120%) at the "
          "enchanting table hits at its real condition and as fine",
          "[Equipment][TES5DamageFormula]")
{
  PartOne& p = GetPartOne();
  DoConnect(p, 0);
  p.CreateActor(0xff000000, { 0, 0, 0 }, 0, 0x3c);
  p.SetUserActor(0, 0xff000000);
  auto& ac = p.worldState.GetFormAt<MpActor>(0xff000000);

  HitData hitData;
  hitData.target = 0x14;
  hitData.aggressor = 0x14;
  hitData.source = kTypedNameDagger;
  const auto formula = DamageFormulaWithoutCriticals();

  auto reportWorn = [&](const std::string& name,
                        std::optional<uint32_t> enchantmentId) {
    nlohmann::json entry = { { "baseId", kTypedNameDagger },
                             { "count", 1 },
                             { "worn", true },
                             { "name", name } };
    if (enchantmentId) {
      entry["enchantmentId"] = *enchantmentId;
    }
    auto j = jEquipment;
    j["idx"] = ac.GetIdx();
    j["data"]["numChanges"] = ac.GetEquipment().numChanges + 1;
    j["data"]["inv"]["entries"] = nlohmann::json::array({ entry });
    DoMessage(p, 0, j);
  };

  // A plain dagger, enchanted: the pack holds it with no name.
  ac.SetInventory(
    TypedNamePack({ TypedNameStack(std::nullopt, kTypedNameEnchantment) }));
  reportWorn("Iron Dagger (Masterwork) (120%)", kTypedNameEnchantment);
  REQUIRE(ac.GetEquipment().inv.entries.size() == 1);
  REQUIRE(ac.GetEquipment().inv.entries[0].name == std::nullopt);
  // Thornswood #8432: times a Nord person's One-Handed 20, 1 + 20 / 200.
  // Thornswood #9063: from one person on another, times Expert's 0.75.
  REQUIRE(formula.CalculateDamage(ac, ac, hitData) ==
          Catch::Approx(4.4f * 0.75f));

  // A real masterwork dagger at 85%, reported at 120%: masterwork at its
  // real 85% (Thornswood #8611: 2.25% less), never the 120% it claimed.
  ac.SetInventory(
    TypedNamePack({ TypedNameStack("Iron Dagger (Masterwork) (85%)") }));
  reportWorn("Iron Dagger (Masterwork) (120%)", std::nullopt);
  REQUIRE(ac.GetEquipment().inv.entries[0].name ==
          "Iron Dagger (Masterwork) (85%)");
  REQUIRE(formula.CalculateDamage(ac, ac, hitData) ==
          Catch::Approx(4.4f * 1.1f * 0.9775f * 0.75f));

  p.DestroyActor(0xff000000);
  DoDisconnect(p, 0);
}
