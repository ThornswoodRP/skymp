#include "ActionListener.h"
#include "HitMessage.h"
#include "formulas/TES5DamageFormula.h"
#include "TestUtils.hpp"
#include "libespm/ENCH.h"
#include "libespm/WEAP.h"
#include <algorithm>
#include <catch2/catch_all.hpp>
#include <fmt/format.h>

PartOne& GetPartOne();

// Thornswood #9538: a staff casts the enchantment of the staff in the hand
// that casts it. Until then the platform dropped every staff cast and the
// server refused one as a spell nobody had learned or held, so the Sanguine
// Rose's dremora, and anything else a staff's cast does, never followed.

namespace {
constexpr uint32_t kSanguineRose = 0x1CB36; // WEAP, Skyrim.esm, a staff
constexpr uint32_t kIronSword = 0x12EB7;    // WEAP, Skyrim.esm, a sword
constexpr uint32_t kCaster = 0xff000ABC;
constexpr uint32_t kNeighbour = 0xff000FFF;

class CastListener : public FakeListener
{
public:
  bool OnMpApiEvent(const GameModeEvent& event) override
  {
    if (std::string(event.GetName()) == "onSpellCast") {
      ++heard;
      args = event.GetArgumentsJsonArray();
    }
    return true;
  }

  int heard = 0;
  std::string args;
};

// The staff's own enchantment, read the way the server reads it.
uint32_t StaffEnchantment(PartOne& partOne)
{
  const auto& browser = partOne.worldState.GetEspm().GetBrowser();
  const auto staff = browser.LookupById(kSanguineRose);
  const auto* record = espm::Convert<espm::WEAP>(staff.rec);
  REQUIRE(record);
  const auto local =
    record->GetData(partOne.worldState.GetEspmCache()).enchantmentFormId;
  REQUIRE(local != 0);
  return staff.ToGlobalId(local);
}

nlohmann::json StaffCastMessage(uint32_t spell, int32_t castingSource)
{
  nlohmann::json data = { { "caster", 0x14 },
                          { "target", 0 },
                          { "spell", spell },
                          { "isDualCasting", false },
                          { "interruptCast", false },
                          { "castingSource", castingSource },
                          { "aimAngle", 0.f },
                          { "aimHeading", 0.f },
                          { "actorAnimationVariables",
                            { { "booleans", nlohmann::json::array() },
                              { "floats", nlohmann::json::array() },
                              { "integers", nlohmann::json::array() } } } };
  return nlohmann::json{ { "t", MsgType::SpellCast }, { "data", data } };
}

struct StaffHeard
{
  int casts = 0;
  std::string args;
  bool neighbourSawIt = false;
};

// The caster on user 0 holds `weapon` in `hand` and casts `spell` from
// `castingSource`; a neighbour on user 1 stands beside them. The caster's
// spell list is the server's own (authoritative) and holds nothing, so no
// spell of theirs could pass for the cast.
StaffHeard CastHolding(uint32_t weapon, Inventory::Worn hand, uint32_t spell,
           int32_t castingSource)
{
  PartOne& partOne = GetPartOne();
  auto listener = std::make_shared<CastListener>();
  partOne.AddListener(listener);

  DoConnect(partOne, 0);
  partOne.CreateActor(kCaster, { 1.f, 2.f, 3.f }, 180.f, 0x3c);
  auto& caster = partOne.worldState.GetFormAt<MpActor>(kCaster);
  caster.SetPropertyValueDump("_skympAuthoritativeSpells", "true", false,
                              false);
  GiveStoredAppearance(caster, NordAppearance());
  partOne.SetUserActor(0, kCaster);

  DoConnect(partOne, 1);
  partOne.CreateActor(kNeighbour, { 1.f, 2.f, 3.f }, 180.f, 0x3c);
  GiveStoredAppearance(partOne.worldState.GetFormAt<MpActor>(kNeighbour),
                       NordAppearance());
  partOne.SetUserActor(1, kNeighbour);

  caster.AddItem(weapon, 1);
  Equipment eq;
  eq.inv.AddItem(weapon, 1);
  eq.inv.entries[0].SetWorn(hand);
  caster.SetEquipment(eq);

  partOne.Messages().clear();
  DoMessage(partOne, 0, StaffCastMessage(spell, castingSource));

  StaffHeard heard;
  heard.casts = listener->heard;
  heard.args = listener->args;
  heard.neighbourSawIt = std::any_of(
    partOne.Messages().begin(), partOne.Messages().end(),
    [](auto& m) { return m.userId == 1 && m.j["t"] == MsgType::SpellCast; });

  partOne.DestroyActor(kCaster);
  partOne.DestroyActor(kNeighbour);
  DoDisconnect(partOne, 0);
  DoDisconnect(partOne, 1);
  auto& ls = partOne.worldState.listeners;
  ls.erase(std::remove(ls.begin(), ls.end(), listener), ls.end());
  return heard;
}
}

TEST_CASE("A staff's cast from the hand that holds it reaches the server",
          "[StaffCast][espm]")
{
  PartOne& partOne = GetPartOne();
  const auto enchantment = StaffEnchantment(partOne);

  const auto right =
    CastHolding(kSanguineRose, Inventory::Worn::Right, enchantment, 1);
  REQUIRE(right.casts == 1);
  REQUIRE(right.args == fmt::format("[{},{},{}]", kCaster, enchantment, 1));
  REQUIRE(right.neighbourSawIt);

  const auto left = CastHolding(kSanguineRose, Inventory::Worn::Left, enchantment, 0);
  REQUIRE(left.casts == 1);
  REQUIRE(left.neighbourSawIt);
}

TEST_CASE("A staff's enchantment cast from a hand that does not hold it is "
          "refused",
          "[StaffCast][espm]")
{
  PartOne& partOne = GetPartOne();
  const auto enchantment = StaffEnchantment(partOne);

  // The staff is in the left hand; the cast says the right.
  const auto otherHand =
    CastHolding(kSanguineRose, Inventory::Worn::Left, enchantment, 1);
  REQUIRE(otherHand.casts == 0);
  REQUIRE(!otherHand.neighbourSawIt);

  // A sword in the casting hand casts no staff's enchantment.
  const auto sword = CastHolding(kIronSword, Inventory::Worn::Right, enchantment, 1);
  REQUIRE(sword.casts == 0);
  REQUIRE(!sword.neighbourSawIt);

  // Not from the voice or an instant source, staff in hand or not.
  const auto voice =
    CastHolding(kSanguineRose, Inventory::Worn::Right, enchantment, 2);
  REQUIRE(voice.casts == 0);
}

// Thornswood #9591: what a staff's bolt does to who it hits. The client names
// the staff's enchantment as the hit's source, as the game does.
namespace {
constexpr uint32_t kStaffFirebolt = 0x4C6CA;     // WEAP, StaffFirebolt
constexpr uint32_t kFireboltEnch = 0x4C6CB;      // ENCH, 25 fire damage
constexpr uint32_t kStaffFireball = 0x29B82;     // WEAP, StaffFireball
constexpr uint32_t kFireballEnch = 0x29B59;      // ENCH, 40 over 15 feet
constexpr uint32_t kStaffWallOfFlames = 0x29B85; // WEAP, StaffWallofFlames
constexpr uint32_t kWallOfFlamesEnch = 0x29B5D;  // ENCH, a stream: 8 for 3 s
constexpr uint32_t kFireboltSpell = 0x12FD0;     // SPEL, Firebolt, 25
constexpr uint32_t kFirstStruck = 0xff000B00;

// The caster on user 0 holds `weapon` in `hand`, three people stand around,
// and the caster's client says it cast `source` from that hand and struck each
// of them once. Answers the health each has left. The caster's spell list is the server's own and
// holds nothing.
std::vector<float> HealthAfterHits(uint32_t weapon, Inventory::Worn hand,
                                   uint32_t source)
{
  PartOne& partOne = GetPartOne();
  partOne.SetDamageFormula(
    std::make_unique<TES5DamageFormula>(DamageFormulaWithoutCriticals()));
  DoConnect(partOne, 0);
  partOne.CreateActor(kCaster, { 0.f, 0.f, 0.f }, 0.f, 0x3c);
  partOne.SetUserActor(0, kCaster);
  auto& caster = partOne.worldState.GetFormAt<MpActor>(kCaster);
  caster.SetPropertyValueDump("_skympAuthoritativeSpells", "true", false,
                              false);
  caster.AddItem(weapon, 1);
  Equipment eq;
  eq.inv.AddItem(weapon, 1);
  eq.inv.entries[0].SetWorn(hand);
  caster.SetEquipment(eq);

  std::vector<float> left;
  for (uint32_t i = 0; i < 3; ++i) {
    partOne.CreateActor(kFirstStruck + i, { 100.f, 50.f * i, 0.f }, 0.f, 0x3c);
  }
  DoMessage(partOne, 0,
            StaffCastMessage(source, hand == Inventory::Worn::Left ? 0 : 1));
  RawMessageData raw;
  raw.userId = 0;
  for (uint32_t i = 0; i < 3; ++i) {
    HitMessage hit;
    hit.data.aggressor = 0x14;
    hit.data.target = kFirstStruck + i;
    hit.data.source = source;
    partOne.GetActionListener().OnHit(raw, hit);
  }
  for (uint32_t i = 0; i < 3; ++i) {
    auto& struck = partOne.worldState.GetFormAt<MpActor>(kFirstStruck + i);
    left.push_back(struck.GetActorValues().healthPercentage);
    partOne.DestroyActor(kFirstStruck + i);
  }
  partOne.DestroyActor(kCaster);
  DoDisconnect(partOne, 0);
  return left;
}

float StaffBaseDamage(uint32_t id)
{
  auto& world = GetPartOne().worldState;
  return TES5DamageFormula::GetBaseSpellDamage(
    world, world.GetEspm().GetBrowser().LookupById(id));
}
}

TEST_CASE("A staff's enchantment says how it is cast", "[StaffCast][espm]")
{
  auto& world = GetPartOne().worldState;
  const auto castOf = [&](uint32_t id) {
    const auto data = espm::GetData<espm::ENCH>(id, &world);
    REQUIRE(data.enchantmentItem);
    return data.enchantmentItem->castType;
  };
  REQUIRE(castOf(kFireboltEnch) == espm::SPEL::CastType::FireAndForget);
  REQUIRE(castOf(kWallOfFlamesEnch) == espm::SPEL::CastType::Concentration);
}

TEST_CASE("A staff's base damage is its enchantment's", "[StaffCast][espm]")
{
  REQUIRE(StaffBaseDamage(kFireboltEnch) == 25.f);
  REQUIRE(StaffBaseDamage(kFireballEnch) == 40.f);
  // A stream keeps arriving as hits, so its seconds are not counted again.
  REQUIRE(StaffBaseDamage(kWallOfFlamesEnch) == 8.f);
  // The Sanguine Rose summons and hurts nobody itself.
  REQUIRE(StaffBaseDamage(StaffEnchantment(GetPartOne())) == 0.f);
}

TEST_CASE("A staff's bolt hurts everybody it hits", "[StaffCast][espm]")
{
  const auto firebolt =
    HealthAfterHits(kStaffFirebolt, Inventory::Worn::Right, kFireboltEnch);
  for (const float health : firebolt) {
    REQUIRE(health < 1.f);
    REQUIRE(health > 0.f);
  }

  // One landing that catches three people hurts all three, and more than the
  // weaker staff does.
  const auto fireball =
    HealthAfterHits(kStaffFireball, Inventory::Worn::Left, kFireballEnch);
  for (const float health : fireball) {
    REQUIRE(health < firebolt[0]);
    REQUIRE(health == fireball[0]);
  }
}

TEST_CASE("Only the staff in hand hurts", "[StaffCast][espm]")
{
  const std::vector<float> unhurt{ 1.f, 1.f, 1.f };
  // Another staff's enchantment, a sword in hand, and a spell nobody learned.
  REQUIRE(HealthAfterHits(kStaffFirebolt, Inventory::Worn::Right,
                          kFireballEnch) == unhurt);
  REQUIRE(HealthAfterHits(kIronSword, Inventory::Worn::Right,
                          kFireboltEnch) == unhurt);
  REQUIRE(HealthAfterHits(kStaffFirebolt, Inventory::Worn::Right,
                          kFireboltSpell) == unhurt);
}
