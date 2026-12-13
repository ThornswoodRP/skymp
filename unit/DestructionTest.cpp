#include "TestFormIds.h"
#include "TestUtils.hpp"
#include <catch2/catch_all.hpp>

#include "ActionListener.h"
#include "Destruction.h"
#include "Explosions.h"
#include "HitMessage.h"
#include "MpObjectReference.h"
#include "libespm/Destruction.h"
#include "libespm/EXPL.h"
#include "libespm/REFR.h"
#include "script_classes/PapyrusObjectReference.h"
#include "script_objects/EspmGameObject.h"
#include <chrono>
#include <optional>
#include <simdjson.h>
#include <string>

// THORNSWOOD (Thornswood #8582). The server keeps destruction: a hit or an
// explosion damages a destructible reference, which goes through its
// record's stages; every client near is told the stage, a save keeps it,
// and an explosion the server sets off reaches what is near it. A hanging
// oil lamp an arrow breaks and the oil pool it sets alight work by these.

PartOne& GetPartOne();
extern espm::Loader& GetEspmLoader();

// Everything here is in the file's own namespace: the tests are compiled
// eight files to one (cmake/thornswood_unity_build.cmake).
namespace DestructionTest {
namespace {

using namespace std::chrono_literals;

constexpr uint32_t kStatic = 0x7e8c9;     // a plain static to place things at

const auto kWorn = [] {
  Inventory::ExtraData extra;
  extra.worn_ = true;
  return extra;
}();

struct Destructible
{
  uint32_t baseId = 0;
  std::string type;
  espm::DestructionData data;
};

// A destructible base from the masters: two stages or more, the first of
// which leaves the reference on and takes damage from outside.
std::optional<Destructible> FindDestructible()
{
  auto& br = GetEspmLoader().GetBrowser();
  for (const char* type : { "ACTI", "MSTT", "CONT", "LIGH", "DOOR" }) {
    for (const auto& lookup : br.GetDistinctRecordsByType(type)) {
      auto data = espm::GetDestructionData(lookup.rec, br.GetCache());
      if (!data.present || data.health <= 0 || data.stages.size() < 2) {
        continue;
      }
      const auto& first = *Destruction::StageData(data, 1);
      if (first.flags != 0 || first.healthPercent >= 100 ||
          Destruction::StageFor(data, Destruction::DamageToReach(data, 1)) !=
            1) {
        continue;
      }
      return Destructible{ lookup.ToGlobalId(lookup.rec->GetId()), type,
                           std::move(data) };
    }
  }
  return std::nullopt;
}

// An explosion from the masters that reaches and harms what is near it.
std::optional<uint32_t> FindExplosion()
{
  auto& br = GetEspmLoader().GetBrowser();
  for (const auto& lookup : br.GetDistinctRecordsByType("EXPL")) {
    const auto data = reinterpret_cast<const espm::EXPL*>(lookup.rec)
                        ->GetData(br.GetCache());
    if (data.radius >= 50.f && data.damage >= 1.f) {
      return lookup.ToGlobalId(lookup.rec->GetId());
    }
  }
  return std::nullopt;
}

MpObjectReference& Place(PartOne& partOne, uint32_t formId, uint32_t baseId,
                         const std::string& type, const NiPoint3& pos)
{
  auto refr = std::make_unique<MpObjectReference>(
    LocationalData{ pos, {}, FormDesc::Tamriel() },
    partOne.CreateFormCallbacks(), baseId, type);
  partOne.worldState.AddForm(std::move(refr), formId);
  auto& placed = partOne.worldState.GetFormAt<MpObjectReference>(formId);
  placed.ForceSubscriptionsUpdate();
  return placed;
}

std::vector<nlohmann::json> DestructionUpdates(PartOne& partOne,
                                               uint32_t refrId)
{
  std::vector<nlohmann::json> res;
  for (const auto& m : partOne.Messages()) {
    if (m.userId == 0 && m.j["t"] == MsgType::UpdateProperty &&
        m.j["propName"] == "destruction" && m.j["refrId"] == refrId) {
      res.push_back(
        nlohmann::json::parse(m.j.at("dataDump").get<std::string>()));
    }
  }
  return res;
}

MpChangeForm ThroughJson(const MpChangeForm& changeForm)
{
  simdjson::dom::parser parser;
  const std::string dump = MpChangeForm::ToJson(changeForm).dump();
  simdjson::dom::element element = parser.parse(dump).value();
  return MpChangeForm::JsonToChangeForm(element);
}

}

TEST_CASE("Damage takes a destructible reference through its stages, kept "
          "and shown",
          "[Destruction][espm]")
{
  const auto destructible = FindDestructible();
  REQUIRE(destructible);
  const auto& data = destructible->data;

  PartOne& p = GetPartOne();
  DoConnect(p, 0);
  p.CreateActor(0xff000000, { 0, 0, 0 }, 0, 0x3c);
  p.SetUserActor(0, 0xff000000);
  auto& refr = Place(p, 0xff00a582, destructible->baseId, destructible->type,
                     { 10, 0, 0 });
  p.Messages().clear();

  CHECK(refr.GetDestructionStage() == 0);
  const float toFirst = Destruction::DamageToReach(data, 1);
  REQUIRE(refr.DamageObject(toFirst, Destruction::DamageKind::External));
  CHECK(refr.GetDestructionStage() == 1);
  CHECK(refr.GetDestructionDamage() == Catch::Approx(toFirst));

  // Every client near is told, and a save keeps it.
  auto updates = DestructionUpdates(p, refr.GetFormId());
  REQUIRE(updates.size() == 1);
  CHECK(updates[0]["stage"] == 1);
  CHECK(updates[0]["damage"].get<float>() == Catch::Approx(toFirst));
  CHECK(ThroughJson(refr.GetChangeForm()).destructionDamage ==
        Catch::Approx(toFirst));

  // A client that streams it in later gets the stage in what it is made by.
  CreateActorMessage created;
  refr.VisitProperties(created, VisitPropertiesMode::All);
  REQUIRE(created.props.destructionStage);
  CHECK(*created.props.destructionStage == 1);

  // Mended, it is whole again everywhere.
  p.Messages().clear();
  refr.ClearDestruction();
  CHECK(refr.GetDestructionStage() == 0);
  updates = DestructionUpdates(p, refr.GetFormId());
  REQUIRE(updates.size() == 1);
  CHECK(updates[0]["stage"] == 0);
  CreateActorMessage mended;
  refr.VisitProperties(mended, VisitPropertiesMode::All);
  CHECK(!mended.props.destructionStage);

  // No damage, or damage that is not a number, changes nothing.
  CHECK(!refr.DamageObject(0.f, Destruction::DamageKind::External));
  CHECK(!refr.DamageObject(-5.f, Destruction::DamageKind::External));
  CHECK(!refr.DamageObject(std::numeric_limits<float>::quiet_NaN(),
                           Destruction::DamageKind::External));
  CHECK(refr.GetDestructionDamage() == 0.f);

  // A reference whose base has no destruction takes none.
  auto& plain = Place(p, 0xff00a583, kStatic, "STAT", { 20, 0, 0 });
  CHECK(!plain.DamageObject(10.f, Destruction::DamageKind::External));
  CHECK(plain.GetDestructionStage() == 0);

  p.worldState.DestroyForm(0xff00a582);
  p.worldState.DestroyForm(0xff00a583);
  p.DestroyActor(0xff000000);
  DoDisconnect(p, 0);
}

TEST_CASE("Papyrus reads and changes destruction", "[Destruction][espm]")
{
  const auto destructible = FindDestructible();
  REQUIRE(destructible);

  PartOne& p = GetPartOne();
  auto& refr = Place(p, 0xff00a584, destructible->baseId, destructible->type,
                     { 0, 0, 0 });
  PapyrusObjectReference papyrus;
  CHECK(papyrus.GetCurrentDestructionStage(refr.ToVarValue(), {}) ==
        VarValue(0));
  papyrus.DamageObject(
    refr.ToVarValue(),
    { VarValue(Destruction::DamageToReach(destructible->data, 1)) });
  CHECK(papyrus.GetCurrentDestructionStage(refr.ToVarValue(), {}) ==
        VarValue(1));
  papyrus.ClearDestruction(refr.ToVarValue(), {});
  CHECK(papyrus.GetCurrentDestructionStage(refr.ToVarValue(), {}) ==
        VarValue(0));

  p.CreateActor(0xff000001, { 0, 0, 0 }, 0, 0x3c);
  auto& actor = p.worldState.GetFormAt<MpActor>(0xff000001);
  papyrus.SetActorCause(refr.ToVarValue(), { actor.ToVarValue() });
  CHECK(refr.GetActorCause() == 0xff000001);
  CHECK(papyrus.GetActorCause(refr.ToVarValue(), {}) == actor.ToVarValue());

  p.worldState.DestroyForm(0xff00a584);
  p.DestroyActor(0xff000001);
}

TEST_CASE("A weapon hit damages a destructible object", "[Destruction][Hit]"
          "[espm]")
{
  const auto destructible = FindDestructible();
  REQUIRE(destructible);

  PartOne& p = GetPartOne();
  DoConnect(p, 0);
  p.CreateActor(0xff000000, { 0, 0, 0 }, 0, 0x3c);
  p.SetUserActor(0, 0xff000000);
  auto& ac = p.worldState.GetFormAt<MpActor>(0xff000000);
  ac.AddItem(kIronDagger, 1);
  Equipment eq;
  eq.inv.entries.push_back(Inventory::Entry(kIronDagger, 1, kWorn));
  ac.SetEquipment(eq);
  auto& refr = Place(p, 0xff00a585, destructible->baseId, destructible->type,
                     { 10, 0, 0 });

  RawMessageData raw;
  raw.userId = 0;
  HitMessage hit;
  hit.data.aggressor = 0x14;
  hit.data.target = refr.GetFormId();
  hit.data.source = kIronDagger;
  p.GetActionListener().OnHit(raw, hit);

  CHECK(refr.GetDestructionDamage() ==
        Catch::Approx(std::min(4.f, static_cast<float>(
                                      destructible->data.health))));
  CHECK(refr.GetActorCause() == 0xff000000);

  p.worldState.DestroyForm(0xff00a585);
  p.DestroyActor(0xff000000);
  DoDisconnect(p, 0);
}

TEST_CASE("An explosion reaches what is near it and every client sees it",
          "[Destruction][espm]")
{
  const auto destructible = FindDestructible();
  REQUIRE(destructible);
  const auto explosionId = FindExplosion();
  REQUIRE(explosionId);

  PartOne& p = GetPartOne();
  DoConnect(p, 0);
  p.CreateActor(0xff000000, { 0, 0, 0 }, 0, 0x3c);
  p.SetUserActor(0, 0xff000000);
  auto& person = p.worldState.GetFormAt<MpActor>(0xff000000);
  auto& at = Place(p, 0xff00a586, kStatic, "STAT", { 10, 0, 0 });
  auto& near = Place(p, 0xff00a587, destructible->baseId, destructible->type,
                     { 20, 0, 0 });
  auto& far = Place(p, 0xff00a588, destructible->baseId, destructible->type,
                    { 3000, 0, 0 });

  SECTION("Set off by the server")
  {
    CHECK(Explosions::Detonate(at, *explosionId, 0, false) >= 1);
  }
  SECTION("Placed by a script")
  {
    p.Messages().clear();
    PapyrusObjectReference papyrus;
    auto explosion = std::make_shared<EspmGameObject>(
      GetEspmLoader().GetBrowser().LookupById(*explosionId));
    CHECK(papyrus.PlaceAtMe(at.ToVarValue(),
                            { VarValue(explosion), VarValue(1),
                              VarValue(false), VarValue(false) }) ==
          VarValue::None());
    p.Tick();
    size_t snippets = 0;
    for (const auto& m : p.Messages()) {
      if (m.userId == 0 && m.j["t"] == MsgType::SpSnippet &&
          m.j["function"] == "PlaceAtMe" &&
          m.j["arguments"][0]["formId"] == *explosionId) {
        ++snippets;
      }
    }
    CHECK(snippets == 1);
  }

  CHECK(near.GetDestructionDamage() > 0.f);
  CHECK(far.GetDestructionDamage() == 0.f);
  // A person's own client sets the explosion off and hurts its own
  // character, so the server does not hurt it a second time.
  CHECK(person.GetChangeForm().actorValues.healthPercentage == 1.f);

  p.worldState.DestroyForm(0xff00a586);
  p.worldState.DestroyForm(0xff00a587);
  p.worldState.DestroyForm(0xff00a588);
  p.DestroyActor(0xff000000);
  DoDisconnect(p, 0);
}

TEST_CASE("A moveable static with destruction stages is the server's",
          "[Destruction][espm]")
{
  auto& br = GetEspmLoader().GetBrowser();
  auto& cache = br.GetCache();
  constexpr uint32_t kInitiallyDisabled = 0x800;
  constexpr uint32_t kDeleted = 0x20;
  std::optional<uint32_t> destructible;
  std::optional<uint32_t> plain;
  for (const auto& lookup : br.GetDistinctRecordsByType("REFR")) {
    if (lookup.rec->GetType() != "REFR" ||
        (lookup.rec->GetFlags() & (kInitiallyDisabled | kDeleted))) {
      continue;
    }
    const auto data =
      reinterpret_cast<const espm::REFR*>(lookup.rec)->GetData(cache);
    const auto base = br.LookupById(lookup.ToGlobalId(data.baseId));
    if (!base.rec || base.rec->GetType() != "MSTT") {
      continue;
    }
    const bool stages =
      !espm::GetDestructionData(base.rec, cache).stages.empty();
    auto& slot = stages ? destructible : plain;
    if (!slot) {
      slot = lookup.ToGlobalId(lookup.rec->GetId());
    }
    if (destructible && plain) {
      break;
    }
  }
  REQUIRE(destructible);
  REQUIRE(plain);

  PartOne& p = GetPartOne();
  const auto kept = p.worldState.LookupFormById(*destructible);
  REQUIRE(kept);
  REQUIRE(kept->AsObjectReference());
  CHECK(kept->AsObjectReference()->GetBaseType() == "MSTT");
  // One with no stages holds nothing the server keeps.
  CHECK(!p.worldState.LookupFormById(*plain));
}

}
