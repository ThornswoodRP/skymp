#include "TestUtils.hpp"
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

nlohmann::json CastMessage(uint32_t spell, int32_t castingSource)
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

nlohmann::json NordAppearance()
{
  auto data = jAppearance["data"];
  data["raceId"] = 0x13746; // NordRace, Skyrim.esm
  return data;
}

struct Heard
{
  int casts = 0;
  std::string args;
  bool neighbourSawIt = false;
};

// The caster on user 0 holds `weapon` in `hand` and casts `spell` from
// `castingSource`; a neighbour on user 1 stands beside them. The caster's
// spell list is the server's own (authoritative) and holds nothing, so no
// spell of theirs could pass for the cast.
Heard Cast(uint32_t weapon, Inventory::Worn hand, uint32_t spell,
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
  DoMessage(partOne, 0, CastMessage(spell, castingSource));

  Heard heard;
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
    Cast(kSanguineRose, Inventory::Worn::Right, enchantment, 1);
  REQUIRE(right.casts == 1);
  REQUIRE(right.args == fmt::format("[{},{},{}]", kCaster, enchantment, 1));
  REQUIRE(right.neighbourSawIt);

  const auto left = Cast(kSanguineRose, Inventory::Worn::Left, enchantment, 0);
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
    Cast(kSanguineRose, Inventory::Worn::Left, enchantment, 1);
  REQUIRE(otherHand.casts == 0);
  REQUIRE(!otherHand.neighbourSawIt);

  // A sword in the casting hand casts no staff's enchantment.
  const auto sword = Cast(kIronSword, Inventory::Worn::Right, enchantment, 1);
  REQUIRE(sword.casts == 0);
  REQUIRE(!sword.neighbourSawIt);

  // Not from the voice or an instant source, staff in hand or not.
  const auto voice =
    Cast(kSanguineRose, Inventory::Worn::Right, enchantment, 2);
  REQUIRE(voice.casts == 0);
}
