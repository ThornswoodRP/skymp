#include "TestFormIds.h"
#include "TestUtils.hpp"
#include <catch2/catch_all.hpp>

#include "ActionListener.h"
#include "Destruction.h"
#include "Explosions.h"
#include "HitMessage.h"
#include "MpObjectReference.h"
#include "PartOneListener.h"
#include "gamemode_events/GameModeEvent.h"
#include "libespm/Destruction.h"
#include "libespm/REFR.h"
#include "script_classes/PapyrusFormList.h"
#include "script_classes/PapyrusObjectReference.h"
#include "script_objects/EspmGameObject.h"
#include <chrono>
#include <simdjson.h>
#include <string>
#include <vector>

// THORNSWOOD (Thornswood #8582). The server keeps destruction: a hit or an
// explosion damages a destructible reference, which goes through its
// record's stages; every client near is told the stage, a save keeps it,
// and an explosion the server sets off reaches what is near it. A hanging
// oil lamp an arrow breaks and the oil pool it sets alight work by these.
// The ids are the masters' records, as DestructionRecordsTest printed them
// in the fork's CI.

PartOne& GetPartOne();
extern espm::Loader& GetEspmLoader();

// Everything here is in the file's own namespace: the tests are compiled
// eight files to one (cmake/thornswood_unity_build.cmake).
namespace DestructionTest {
namespace {

using namespace std::chrono_literals;

constexpr uint32_t kStatic = 0x7e8c9;      // a plain static to place things at
constexpr uint32_t kOilPool = 0x862cc;     // ACTI TrapOilPool01
constexpr uint32_t kFallingLamp = 0x90efc; // ACTI TrapFallingOilLamp01
// FXSpiderwebHitStripACT: health 1, one stage at 0% with no flags, so a hit
// or an explosion breaks it.
constexpr uint32_t kSpiderWeb = 0x61501;
// TrapOilLampInitialExplosion, the lamp's last stage's: damage 20, radius
// 280, a fire enchantment.
constexpr uint32_t kLampExplosion = 0x109e70;
constexpr uint32_t kTrapGasOnHit = 0x82e17; // FLST TrapGasOnHit

// Bleak Falls Barrow (BleakFallsBarrow02): a hanging lamp and the oil pool
// nearest under it, 285 units apart middle to middle.
constexpr uint32_t kBleakFallsLamp = 0x9b0ec;
constexpr uint32_t kBleakFallsPool = 0x9b0ed;
// Another of its pools, the one linked to the torch light (Thornswood #8917).
constexpr uint32_t kBleakFallsLinkedPool = 0x9b0e0;

// Bleak Falls Barrow (BleakFallsBarrow01): a web across the way in,
// FXspiderWebKitDestructible, health 10, a first stage at 99% that caps
// damage and a cut stage at 0% (Thornswood #8990).
constexpr uint32_t kBleakFallsBarrow01 = 0x371de;
constexpr uint32_t kBleakFallsWeb = 0x800d5;
constexpr uint32_t kWebKit = 0xec3de;

const auto kWorn = [] {
  Inventory::ExtraData extra;
  extra.worn_ = true;
  return extra;
}();

espm::DestructionData DataOf(uint32_t baseId)
{
  auto rules = Destruction::RulesFor(GetEspmLoader(), baseId);
  REQUIRE(rules);
  return rules->data;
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

MpObjectReference& FromMasters(PartOne& partOne, uint32_t formId)
{
  const auto form = partOne.worldState.LookupFormById(formId);
  REQUIRE(form);
  REQUIRE(form->AsObjectReference());
  return *form->AsObjectReference();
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

// Runs the server's clock a second at a time until the reference is
// disabled or the seconds run out, and gives every stage it went through.
std::vector<int> BurnDown(PartOne& p, MpObjectReference& refr,
                          std::chrono::system_clock::time_point& now,
                          int seconds)
{
  std::vector<int> stages = { refr.GetDestructionStage() };
  for (int i = 0; i < seconds && !refr.IsDisabled(); ++i) {
    now += 1s;
    p.Tick();
    if (refr.GetDestructionStage() != stages.back()) {
      stages.push_back(refr.GetDestructionStage());
    }
  }
  return stages;
}

}

TEST_CASE("The oil traps' stages as Papyrus numbers them",
          "[Destruction][espm]")
{
  const auto pool = DataOf(kOilPool);
  REQUIRE(pool.stages.size() == 4);
  CHECK(Destruction::StageFor(pool, 0.f) == 0);
  // TrapExplosiveGas.GasExplode's damageObject(5) lights it (99%).
  CHECK(Destruction::StageFor(pool, 5.f) == 1);
  for (int stage = 1; stage <= 4; ++stage) {
    CHECK(Destruction::StageFor(
            pool, Destruction::DamageToReach(pool, stage)) == stage);
  }
  // Only the scripts start an oil trap: hits and explosions are refused
  // from the start.
  CHECK(!Destruction::TakesExternalDamage(pool, 0));
  CHECK(!Destruction::TakesExternalDamage(DataOf(kFallingLamp), 0));
  CHECK(Destruction::TakesExternalDamage(DataOf(kSpiderWeb), 0));
}

TEST_CASE("Damage takes a destructible reference through its stages, kept "
          "and shown",
          "[Destruction][espm]")
{
  const auto data = DataOf(kSpiderWeb);

  PartOne& p = GetPartOne();
  DoConnect(p, 0);
  p.CreateActor(0xff000000, { 0, 0, 0 }, 0, 0x3c);
  p.SetUserActor(0, 0xff000000);
  auto& refr = Place(p, 0xff00a582, kSpiderWeb, "ACTI", { 10, 0, 0 });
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

TEST_CASE("A script lights an oil pool and it burns out by its own stages",
          "[Destruction][espm]")
{
  PartOne& p = GetPartOne();
  auto now = std::chrono::system_clock::now();
  p.worldState.SetTimerClock([&] { return now; });
  p.CreateActor(0xff000001, { 0, 0, 0 }, 0, 0x3c);
  auto& actor = p.worldState.GetFormAt<MpActor>(0xff000001);
  auto& pool = Place(p, 0xff00a589, kOilPool, "ACTI", { 10, 0, 0 });
  auto& neighbour = Place(p, 0xff00a58a, kOilPool, "ACTI", { 150, 0, 0 });

  // Hits and explosions do not light it; only its script does.
  CHECK(!pool.DamageObject(10.f, Destruction::DamageKind::External));
  CHECK(pool.GetDestructionDamage() == 0.f);

  // TrapExplosiveGas.GasExplode: setActorCause, then damageObject(5).
  PapyrusObjectReference papyrus;
  papyrus.SetActorCause(pool.ToVarValue(), { actor.ToVarValue() });
  papyrus.DamageObject(pool.ToVarValue(), { VarValue(5.f) });
  CHECK(papyrus.GetCurrentDestructionStage(pool.ToVarValue(), {}) ==
        VarValue(1));

  // 16 a second to 94% (stage 2, its explosion), 12 a second to 12%
  // (stage 3, capped there), 1 a second to 7% (stage 4, disabled).
  const auto stages = BurnDown(p, pool, now, 40);
  CHECK(stages == std::vector<int>{ 1, 2, 3, 4 });
  CHECK(pool.IsDisabled());
  // Its explosion reached the oil beside it, which does not catch fire by
  // damage from outside (only its own script lights it).
  CHECK(neighbour.GetDestructionDamage() == 0.f);

  p.worldState.SetTimerClock({});
  p.worldState.DestroyForm(0xff00a589);
  p.worldState.DestroyForm(0xff00a58a);
  p.DestroyActor(0xff000001);
}

TEST_CASE("A Bleak Falls lamp falls, burns and reaches the oil under it",
          "[Destruction][espm]")
{
  PartOne& p = GetPartOne();
  auto now = std::chrono::system_clock::now();
  p.worldState.SetTimerClock([&] { return now; });
  auto& lamp = FromMasters(p, kBleakFallsLamp);
  auto& pool = FromMasters(p, kBleakFallsPool);
  CHECK(lamp.GetBaseId() == kFallingLamp);
  CHECK(pool.GetBaseId() == kOilPool);

  // The middles are further apart than the explosion's radius; the pool's
  // edge is not.
  CHECK((pool.GetPos() - lamp.GetPos()).Length() > 280.f);
  const float reach =
    Explosions::DistanceToModel(p.worldState, pool, lamp.GetPos());
  INFO("pool edge " << reach << " from the lamp");
  CHECK(reach <= 280.f);

  // An arrow does nothing to the lamp itself: its script drops it.
  CHECK(!lamp.DamageObject(12.f, Destruction::DamageKind::External));
  // TrapFallingOilLampColLayer.switchToFalling: damageObject(10).
  PapyrusObjectReference papyrus;
  papyrus.DamageObject(lamp.ToVarValue(), { VarValue(10.f) });
  CHECK(lamp.GetDestructionStage() == 1);
  // 20 a second to 5%: the last stage sets off its explosion and disables
  // the lamp.
  const auto stages = BurnDown(p, lamp, now, 10);
  CHECK(stages == std::vector<int>{ 1, 2 });
  CHECK(lamp.IsDisabled());
  // Its explosion, set off where the lamp hung, reaches the oil.
  CHECK(Explosions::Detonate(lamp, kLampExplosion, 0, false) >= 1);

  lamp.ClearDestruction();
  lamp.Enable();
  p.worldState.SetTimerClock({});
}

TEST_CASE("Papyrus reads and changes destruction", "[Destruction][espm]")
{
  PartOne& p = GetPartOne();
  auto& refr = Place(p, 0xff00a584, kSpiderWeb, "ACTI", { 0, 0, 0 });
  PapyrusObjectReference papyrus;
  CHECK(papyrus.GetCurrentDestructionStage(refr.ToVarValue(), {}) ==
        VarValue(0));
  papyrus.DamageObject(refr.ToVarValue(), { VarValue(1.f) });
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

TEST_CASE("What the oil traps' scripts call works on the server",
          "[Destruction][espm]")
{
  PartOne& p = GetPartOne();
  auto& br = GetEspmLoader().GetBrowser();
  PapyrusObjectReference papyrus;

  // FormList.HasForm: TrapExplosiveGas asks it of what hit the pool.
  PapyrusFormList formList;
  const auto list = br.LookupById(kTrapGasOnHit);
  const auto flst = espm::Convert<espm::FLST>(list.rec);
  REQUIRE(flst);
  const auto listed = flst->GetData(br.GetCache()).formIds;
  REQUIRE(!listed.empty());
  const VarValue listValue(std::make_shared<EspmGameObject>(list));
  CHECK(formList.HasForm(listValue,
                         { VarValue(std::make_shared<EspmGameObject>(
                           br.LookupById(list.ToGlobalId(listed[0])))) }) ==
        VarValue(true));
  CHECK(formList.HasForm(listValue,
                         { VarValue(std::make_shared<EspmGameObject>(
                           br.LookupById(kIronDagger))) }) ==
        VarValue(false));
  CHECK(formList.HasForm(listValue, { VarValue::None() }) == VarValue(false));

  // Reset puts a reference back where its record placed it.
  auto& lamp = FromMasters(p, kBleakFallsLamp);
  const NiPoint3 placed = lamp.GetPos();
  lamp.SetPos(placed + NiPoint3(0, 0, -200));
  papyrus.Reset(lamp.ToVarValue(), {});
  CHECK((lamp.GetPos() - placed).Length() < 0.01f);

  // A lamp links to nothing: its DisableLinkChain changes nothing.
  CHECK_NOTHROW(papyrus.DisableLinkChain(lamp.ToVarValue(), {}));
  CHECK(!lamp.IsDisabled());

  // A linked reference the server does not hold is no object, not an
  // exception.
  auto& pool = FromMasters(p, kBleakFallsPool);
  CHECK_NOTHROW(papyrus.GetLinkedRef(pool.ToVarValue(), {}));
}

// THORNSWOOD (Thornswood #8918). Plays the gamemode's part: the first stage a
// reference reaches is answered with its reloot time, as the dungeon loot
// block answers it from the place's rest, and every OnReset is counted.
class ComeBackListener : public PartOneListener
{
public:
  ComeBackListener(WorldState& worldState_, uint32_t refrId_,
                   std::optional<std::chrono::system_clock::duration> time_)
    : worldState(worldState_)
    , refrId(refrId_)
    , time(time_)
  {
  }
  void OnConnect(Networking::UserId) override {}
  void OnDisconnect(Networking::UserId) override {}
  void OnCustomPacket(Networking::UserId,
                      const simdjson::dom::element&) override
  {
  }
  bool OnMpApiEvent(const GameModeEvent& event) override
  {
    const std::string name = event.GetName();
    const auto args = nlohmann::json::parse(event.GetArgumentsJsonArray());
    if (args.empty() || args[0].get<uint32_t>() != refrId) {
      return true;
    }
    if (name == "onPapyrusEvent:OnDestructionStageChanged") {
      ++stagesSeen;
      if (stagesSeen == 1 && time) {
        worldState.GetFormAt<MpObjectReference>(refrId).SetRelootTime(*time);
      }
    } else if (name == "onPapyrusEvent:OnReset") {
      ++resets;
    }
    return true;
  }

  WorldState& worldState;
  const uint32_t refrId;
  const std::optional<std::chrono::system_clock::duration> time;
  int stagesSeen = 0;
  int resets = 0;
};

struct ComeBackSetup
{
  // A pool's reloot time stays on it, so the cases without one use the
  // other pool.
  ComeBackSetup(uint32_t poolId,
                std::optional<std::chrono::system_clock::duration> time)
    : p(GetPartOne())
    , now(std::chrono::system_clock::now())
    , pool(FromMasters(p, poolId))
  {
    p.worldState.SetTimerClock([this] { return now; });
    pool.ClearDestruction();
    pool.Enable();
    listener = std::make_shared<ComeBackListener>(p.worldState, poolId, time);
    p.AddListener(listener);
    // Somebody stands beside the pool, so its stages and its coming back
    // are sent to a game.
    DoConnect(p, 0);
    p.CreateActor(0xff000000, pool.GetPos() + NiPoint3{ 0, 120, 0 }, 0,
                  pool.GetCellOrWorld().ToFormId(p.worldState.espmFiles));
    p.SetUserActor(0, 0xff000000);
    pool.ForceSubscriptionsUpdate();
    p.Messages().clear();
  }

  ~ComeBackSetup()
  {
    auto& ls = p.worldState.listeners;
    ls.erase(std::remove(ls.begin(), ls.end(), listener), ls.end());
    pool.ClearDestruction();
    pool.Enable();
    p.DestroyActor(0xff000000);
    DoDisconnect(p, 0);
    p.worldState.SetTimerClock({});
  }

  // Out of sight of everything in the room.
  void WalkOut()
  {
    p.worldState.GetFormAt<MpActor>(0xff000000)
      .SetPos(pool.GetPos() + NiPoint3{ 0, 200000, 0 });
  }

  // TrapExplosiveGas.GasExplode lights it; it burns out by its own stages.
  void LightAndBurnOut()
  {
    PapyrusObjectReference papyrus;
    papyrus.DamageObject(pool.ToVarValue(), { VarValue(5.f) });
    const auto stages = BurnDown(p, pool, now, 40);
    REQUIRE(stages == std::vector<int>{ 1, 2, 3, 4 });
    REQUIRE(pool.IsDisabled());
  }

  int EnableSnippets() const
  {
    int n = 0;
    for (const auto& m : p.Messages()) {
      if (m.userId == 0 && m.j["t"] == MsgType::SpSnippet &&
          m.j["function"] == "Enable" && m.j["selfId"] == pool.GetFormId()) {
        ++n;
      }
    }
    return n;
  }

  PartOne& p;
  std::chrono::system_clock::time_point now;
  MpObjectReference& pool;
  std::shared_ptr<ComeBackListener> listener;
};

TEST_CASE("A used oil pool comes back when its reloot time has passed",
          "[Destruction][Reloot][espm]")
{
  ComeBackSetup s(kBleakFallsPool, std::chrono::minutes(30));
  const auto litAt = std::chrono::system_clock::now();
  s.LightAndBurnOut();

  // Asked once, at its first stage, for the time the gamemode gave.
  CHECK(s.listener->stagesSeen == 4);
  auto moment = s.pool.GetNextRelootMoment();
  REQUIRE(moment);
  CHECK(*moment - litAt >= std::chrono::minutes(30) - 5s);
  CHECK(*moment - litAt <= std::chrono::minutes(30) + 60s);
  CHECK(ThroughJson(s.pool.GetChangeForm()).nextRelootDatetime != 0);

  // A minute short of the time it is still used up.
  s.now += std::chrono::minutes(28);
  s.p.Tick();
  CHECK(s.pool.IsDisabled());
  CHECK(s.pool.GetDestructionStage() == 4);
  CHECK(s.listener->resets == 0);

  // Then it is mended and shown again, in the game beside it as well, and
  // its script gets OnReset, as on a cell reset.
  s.p.Messages().clear();
  s.now += std::chrono::minutes(2);
  s.p.Tick();
  CHECK(!s.pool.IsDisabled());
  CHECK(s.pool.GetDestructionDamage() == 0.f);
  CHECK(s.pool.GetDestructionStage() == 0);
  CHECK(s.pool.GetActorCause() == 0);
  CHECK(s.listener->resets == 1);
  CHECK(!s.pool.GetNextRelootMoment());
  const auto updates = DestructionUpdates(s.p, kBleakFallsPool);
  REQUIRE(!updates.empty());
  CHECK(updates.back()["stage"] == 0);
  // The Enable goes out with the next tick's deferred messages.
  s.p.Tick();
  CHECK(s.EnableSnippets() == 1);

  // Lit again, it burns out and comes back again.
  s.LightAndBurnOut();
  REQUIRE(s.pool.GetNextRelootMoment());
  s.now += std::chrono::minutes(30);
  s.p.Tick();
  CHECK(!s.pool.IsDisabled());
  CHECK(s.listener->resets == 2);
}

TEST_CASE("A used oil pool with no reloot time stays as it burned",
          "[Destruction][Reloot][espm]")
{
  ComeBackSetup s(kBleakFallsLinkedPool, std::nullopt);
  s.LightAndBurnOut();
  CHECK(!s.pool.GetNextRelootMoment());
  s.now += std::chrono::hours(24);
  s.p.Tick();
  CHECK(s.pool.IsDisabled());
  CHECK(s.pool.GetDestructionStage() == 4);
  CHECK(s.listener->resets == 0);
}

// Thornswood #8994. A dungeon's traps come back with its levers and gates, as
// its rooms are put back, and not on a clock while somebody is inside.
TEST_CASE(
  "What was broken is whole again as its room is put back, but for one "
  "with a reloot of its own",
  "[Destruction][Reloot][espm][8994]")
{
  for (const bool ownTime : { false, true }) {
    INFO("a reloot time of its own: " << ownTime);
    const uint32_t poolId = ownTime ? kBleakFallsPool : kBleakFallsLinkedPool;
    ComeBackSetup s(
      poolId,
      ownTime ? std::make_optional<std::chrono::system_clock::duration>(30min)
              : std::nullopt);
    s.LightAndBurnOut();
    auto& world = s.p.worldState;
    const uint32_t room = s.pool.GetCellOrWorld().ToFormId(world.espmFiles);

    s.WalkOut();
    REQUIRE_FALSE(s.pool.IsAnybodyNear());
    const size_t putBack = world.PutRoomsBack({ room });
    CHECK((putBack > 0) == !ownTime);
    CHECK(s.pool.IsDisabled() == ownTime);
    CHECK(s.pool.GetDestructionStage() == (ownTime ? 4 : 0));
    CHECK(s.listener->resets == (ownTime ? 0 : 1));
    if (ownTime) {
      // Its own time still brings it back.
      REQUIRE(s.pool.GetNextRelootMoment());
      s.now += 30min;
      s.p.Tick();
      CHECK_FALSE(s.pool.IsDisabled());
      CHECK(s.pool.GetDestructionStage() == 0);
      CHECK(s.listener->resets == 1);
    }
  }
}

TEST_CASE("A burning reference mended in the meantime takes no more of its "
          "own damage",
          "[Destruction][Reloot][espm]")
{
  ComeBackSetup s(kBleakFallsLinkedPool, std::nullopt);
  PapyrusObjectReference papyrus;
  papyrus.DamageObject(s.pool.ToVarValue(), { VarValue(5.f) });
  REQUIRE(s.pool.GetDestructionStage() == 1);
  // Its second of burning is already on the clock when its script mends it
  // (TrapOilPool's OnReset calls clearDestruction).
  papyrus.ClearDestruction(s.pool.ToVarValue(), {});
  for (int i = 0; i < 5; ++i) {
    s.now += 1s;
    s.p.Tick();
  }
  CHECK(s.pool.GetDestructionDamage() == 0.f);
  CHECK(!s.pool.IsDisabled());
}

TEST_CASE("A reloot is saved for the time it was asked for",
          "[Destruction][Reloot][espm]")
{
  PartOne& p = GetPartOne();
  auto& lamp = FromMasters(p, kBleakFallsLamp);
  REQUIRE(!lamp.GetNextRelootMoment());
  const auto before = std::chrono::system_clock::now();
  // An activator's own reloot time is none; one asked for with ten minutes
  // is saved for ten minutes on, so a restart puts it back for then.
  lamp.RequestReloot(std::chrono::minutes(10));
  const auto moment = lamp.GetNextRelootMoment();
  REQUIRE(moment);
  CHECK(*moment - before >= std::chrono::minutes(10) - 5s);
  CHECK(*moment - before <= std::chrono::minutes(10) + 60s);
  lamp.DoReloot();
  CHECK(!lamp.GetNextRelootMoment());
}

TEST_CASE("A weapon hit damages a destructible object",
          "[Destruction][Hit][espm]")
{
  PartOne& p = GetPartOne();
  DoConnect(p, 0);
  p.CreateActor(0xff000000, { 0, 0, 0 }, 0, 0x3c);
  p.SetUserActor(0, 0xff000000);
  auto& ac = p.worldState.GetFormAt<MpActor>(0xff000000);
  ac.AddItem(kIronDagger, 1);
  Equipment eq;
  eq.inv.entries.push_back(Inventory::Entry(kIronDagger, 1, kWorn));
  ac.SetEquipment(eq);
  auto& refr = Place(p, 0xff00a585, kSpiderWeb, "ACTI", { 10, 0, 0 });

  RawMessageData raw;
  raw.userId = 0;
  HitMessage hit;
  hit.data.aggressor = 0x14;
  hit.data.target = refr.GetFormId();
  hit.data.source = kIronDagger;
  p.GetActionListener().OnHit(raw, hit);

  // The dagger's 4 damage, of the web's 1 health.
  CHECK(refr.GetDestructionDamage() == Catch::Approx(1.f));
  CHECK(refr.GetDestructionStage() == 1);
  CHECK(refr.GetActorCause() == 0xff000000);

  p.worldState.DestroyForm(0xff00a585);
  p.DestroyActor(0xff000000);
  DoDisconnect(p, 0);
}

TEST_CASE("A Bleak Falls web cut by one person is cut for another",
          "[Destruction][Hit][espm]")
{
  // Thornswood #8990: on Main each client cut its own copy of a web, so the
  // next person in found it whole. The server owns the cut now.
  PartOne& p = GetPartOne();
  auto& web = FromMasters(p, kBleakFallsWeb);
  CHECK(web.GetBaseId() == kWebKit);
  const auto data = DataOf(kWebKit);
  CHECK(data.health == 10);
  REQUIRE(data.stages.size() == 2);
  web.ClearDestruction();

  const NiPoint3 beside = web.GetPos() + NiPoint3{ 60, 0, 0 };
  DoConnect(p, 0);
  p.CreateActor(0xff000000, beside, 0, kBleakFallsBarrow01);
  p.SetUserActor(0, 0xff000000);
  DoConnect(p, 1);
  p.CreateActor(0xff000001, beside + NiPoint3{ 0, 60, 0 }, 0,
                kBleakFallsBarrow01);
  p.SetUserActor(1, 0xff000001);
  auto& cutter = p.worldState.GetFormAt<MpActor>(0xff000000);
  cutter.AddItem(kIronDagger, 1);
  Equipment eq;
  eq.inv.entries.push_back(Inventory::Entry(kIronDagger, 1, kWorn));
  cutter.SetEquipment(eq);
  web.ForceSubscriptionsUpdate();
  p.Messages().clear();

  // The first stage caps damage, so one blow never cuts it; blows go on
  // until it is cut.
  std::vector<int> stages = { web.GetDestructionStage() };
  int blows = 0;
  while (web.GetDestructionStage() < 2 && blows < 10) {
    RawMessageData raw;
    raw.userId = 0;
    HitMessage hit;
    hit.data.aggressor = 0x14;
    hit.data.target = kBleakFallsWeb;
    hit.data.source = kIronDagger;
    p.GetActionListener().OnHit(raw, hit);
    ++blows;
    if (web.GetDestructionStage() != stages.back()) {
      stages.push_back(web.GetDestructionStage());
    }
  }
  INFO(blows << " blows");
  CHECK(stages == std::vector<int>{ 0, 1, 2 });
  CHECK(blows > 1);
  CHECK(web.GetDestructionDamage() == Catch::Approx(10.f));

  // The other person's client is told it is cut, as the cutter's is.
  for (Networking::UserId user : { 0, 1 }) {
    int lastStage = -1;
    for (const auto& m : p.Messages()) {
      if (m.userId == user && m.j["t"] == MsgType::UpdateProperty &&
          m.j["propName"] == "destruction" &&
          m.j["refrId"] == kBleakFallsWeb) {
        lastStage = nlohmann::json::parse(
          m.j.at("dataDump").get<std::string>())["stage"];
      }
    }
    INFO("user " << user);
    CHECK(lastStage == 2);
  }

  // Somebody who comes in later is sent it cut, and a save keeps it.
  CreateActorMessage created;
  web.VisitProperties(created, VisitPropertiesMode::All);
  REQUIRE(created.props.destructionStage);
  CHECK(*created.props.destructionStage == 2);
  CHECK(ThroughJson(web.GetChangeForm()).destructionDamage ==
        Catch::Approx(10.f));

  web.ClearDestruction();
  p.DestroyActor(0xff000001);
  DoDisconnect(p, 1);
  p.DestroyActor(0xff000000);
  DoDisconnect(p, 0);
}

TEST_CASE("An explosion reaches what is near it and every client sees it",
          "[Destruction][espm]")
{
  PartOne& p = GetPartOne();
  DoConnect(p, 0);
  p.CreateActor(0xff000000, { 0, 0, 0 }, 0, 0x3c);
  p.SetUserActor(0, 0xff000000);
  auto& person = p.worldState.GetFormAt<MpActor>(0xff000000);
  auto& at = Place(p, 0xff00a586, kStatic, "STAT", { 10, 0, 0 });
  auto& nearWeb = Place(p, 0xff00a587, kSpiderWeb, "ACTI", { 20, 0, 0 });
  auto& farWeb = Place(p, 0xff00a588, kSpiderWeb, "ACTI", { 3000, 0, 0 });

  SECTION("Set off by the server")
  {
    CHECK(Explosions::Detonate(at, kLampExplosion, 0, false) >= 1);
  }
  SECTION("Placed by a script")
  {
    p.Messages().clear();
    PapyrusObjectReference papyrus;
    auto explosion = std::make_shared<EspmGameObject>(
      GetEspmLoader().GetBrowser().LookupById(kLampExplosion));
    CHECK(papyrus.PlaceAtMe(at.ToVarValue(),
                            { VarValue(explosion), VarValue(1),
                              VarValue(false), VarValue(false) }) ==
          VarValue::None());
    p.Tick();
    size_t snippets = 0;
    for (const auto& m : p.Messages()) {
      if (m.userId == 0 && m.j["t"] == MsgType::SpSnippet &&
          m.j["function"] == "PlaceAtMe" &&
          m.j["arguments"][0]["formId"] == kLampExplosion) {
        ++snippets;
      }
    }
    CHECK(snippets == 1);
  }

  CHECK(nearWeb.GetDestructionDamage() > 0.f);
  CHECK(farWeb.GetDestructionDamage() == 0.f);
  // A person's own client sets the explosion off and hurts its own
  // character, so the server does not hurt it a second time.
  CHECK(person.GetChangeForm().actorValues.healthPercentage == 1.f);

  p.worldState.DestroyForm(0xff00a586);
  p.worldState.DestroyForm(0xff00a587);
  p.worldState.DestroyForm(0xff00a588);
  p.DestroyActor(0xff000000);
  DoDisconnect(p, 0);
}

}
