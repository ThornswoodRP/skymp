#include "ActionListener.h"
#include "AttackTimingsForTests.h"
#include "ChangeValuesMessage.h"
#include "CreateActorMessage.h"
#include "DeathStateContainerMessage.h"
#include "HitMessage.h"
#include "TestUtils.hpp"
#include "UpdateMovementMessage.h"
#include "UpdateAnimationMessage.h"
#include "UpdateAnimationMessage.h"
#include "formulas/TES5DamageFormula.h"
#include "gamemode_events/GameModeEvent.h"
#include "libespm/IterateFields.h"
#include "libespm/espm.h"
#include <algorithm>
#include <chrono>
#include <limits>
#include <map>
#include <optional>
#include <set>
#include <string>

PartOne& GetPartOne();

TEST_CASE("NPC faction ranks use the SNAM rank byte rather than the form ID",
          "[ServerNpcCombat][espm]")
{
  auto& p = GetPartOne();
  p.worldState.npcEnabled = true;
  p.worldState.npcAllowEssential = true;
  p.worldState.npcAllowCrimeFaction = true;
  auto form = p.worldState.LookupFormById(0x1a66e);
  REQUIRE(form);
  auto actor = form->AsActor();
  REQUIRE(actor);
  auto lookup = p.GetEspm().GetBrowser().LookupById(actor->GetBaseId());
  auto npc = espm::Convert<espm::NPC_>(lookup.rec);
  REQUIRE(npc);
  auto data = npc->GetData(p.worldState.GetEspmCache());
  size_t index = 0;
  espm::IterateFields_(lookup.rec, [&](const char* type, uint32_t size, const char* bytes) {
    if (std::memcmp(type, "SNAM", 4) || size < 5) return;
    REQUIRE(index < data.factions.size());
    REQUIRE(data.factions[index++].rank == static_cast<int8_t>(bytes[4]));
  }, p.worldState.GetEspmCache());
  REQUIRE(index > 0);
}

namespace {
constexpr uint32_t kCombatNpc = 0xff000100;
constexpr uint32_t kCombatHuman = 0xff000000;
constexpr uint32_t kDagger = 0x1397e;
constexpr uint32_t kUnarmed = 0x1f4;

// Observe the hit chosen by the server, while retaining real Skyrim damage.
class RecordingDamageFormula : public IDamageFormula
{
public:
  float CalculateDamage(const MpActor& aggressor, const MpActor& target,
                        const HitData& hit) const override
  {
    ++calls;
    last = hit;
    return DamageFormulaWithoutCriticals().CalculateDamage(aggressor, target,
                                                           hit);
  }
  float CalculateDamage(const MpActor& aggressor, const MpActor& target,
                        const SpellCastData& spell) const override
  {
    return DamageFormulaWithoutCriticals().CalculateDamage(aggressor, target,
                                                           spell);
  }
  mutable size_t calls = 0;
  mutable HitData last;
};

Equipment DaggerEquipment(bool worn = true)
{
  Inventory::ExtraData extra;
  extra.worn_ = worn;
  Equipment equipment;
  equipment.inv.entries.emplace_back(kDagger, 1, extra);
  return equipment;
}

struct CombatFixture
{
  PartOne& p = GetPartOne();
  RecordingDamageFormula* damage = nullptr;

  CombatFixture()
  {
    p.worldState.npcEnabled = true;
    p.worldState.npcAllowEssential = true;
    p.worldState.npcAllowCrimeFaction = true;
    // Reuse Hulda's real base record; default player base 7 is not an NPC.
    auto hulda = p.worldState.LookupFormById(0x1a66e);
    REQUIRE(hulda);
    REQUIRE(hulda->AsActor());
    auto npc = std::make_unique<MpActor>(
      LocationalData{ { 0, 0, 0 }, {}, FormDesc::Tamriel() },
      p.CreateFormCallbacks(), hulda->AsActor()->GetBaseId());
    p.worldState.AddForm(std::move(npc), kCombatNpc);
    Npc().SetEquipment(Equipment());
    Npc().SetPercentages({ 1, 1, 1 });
    Npc().SetServerControlled(true);
    DoConnect(p, 0);
    p.CreateActor(kCombatHuman, { 0, 40, 0 }, 180, 0x3c);
    p.SetUserActor(0, kCombatHuman);
    Npc().ForceSubscriptionsUpdate();
    Human().SetEquipment(Equipment());
    Human().SetPercentages({ 1, 1, 1 });
    auto formula = std::make_unique<RecordingDamageFormula>();
    damage = formula.get();
    p.SetDamageFormula(std::move(formula));
    Arm(Npc());
    // Drawn long enough ago that the first swing is not held for the draw.
    Npc().DrawServerWeapon(std::chrono::steady_clock::now() - std::chrono::seconds(10));
    // Thornswood #8986: every attack of its race 1 s long, its blow at 0.5 s.
    TimeAttacksOf(Npc());
    p.Messages().clear();
  }
  ~CombatFixture() { p.worldState.attackTimings.Replace(nlohmann::json::object()); }
  MpActor& Npc() { return p.worldState.GetFormAt<MpActor>(kCombatNpc); }
  MpActor& Human() { return p.worldState.GetFormAt<MpActor>(kCombatHuman); }
  void Arm(MpActor& actor)
  {
    actor.AddItem(kDagger, 1);
    actor.SetEquipment(DaggerEquipment());
  }
  // A swing, and when it is accepted, the time to just past its blow at
  // 0.5 s, still within the swing (Thornswood #8986: the blow lands at its
  // hit frame, on a timer).
  bool Attack()
  {
    const bool swung =
      p.GetActionListener().ServerNpcAttack(kCombatNpc, kCombatHuman);
    if (swung) Clock().Advance(std::chrono::milliseconds(600));
    return swung;
  }
  // Past the end of the swing begun last, so the next may start.
  void SwingOver() { Clock().Advance(std::chrono::milliseconds(500)); }
  TestTimerClock& Clock()
  {
    if (!clock) clock.emplace(p.worldState);
    return *clock;
  }
  std::optional<TestTimerClock> clock;
};
}

TEST_CASE("Server NPC attacks use owned equipped weapons or unarmed damage",
          "[ServerNpcCombat][PartOne][espm]")
{
  CombatFixture f;
  uint32_t expectedSource = kDagger;
  SECTION("Equipped owned iron dagger") {}
  SECTION("Empty equipment uses unarmed")
  {
    f.Npc().SetEquipment(Equipment());
    expectedSource = kUnarmed;
  }
  SECTION("An inventory weapon which is not worn is not an equipped attack")
  {
    f.Npc().SetEquipment(DaggerEquipment(false));
    expectedSource = kUnarmed;
  }
  SECTION("Counterfeit equipped weapons cannot enter the damage pipeline")
  {
    f.Npc().SetInventory(Inventory());
    f.Npc().SetEquipment(DaggerEquipment());
    REQUIRE_FALSE(f.Npc().GetInventory().HasItem(kDagger));
    REQUIRE_FALSE(f.Attack());
    REQUIRE(f.damage->calls == 0);
    REQUIRE(f.Human().GetActorValues().healthPercentage == 1.f);
    return;
  }
  REQUIRE(f.Attack());
  REQUIRE(f.damage->calls == 1);
  REQUIRE(f.damage->last.source == expectedSource);
  REQUIRE(f.damage->last.aggressor == kCombatNpc);
  REQUIRE(f.damage->last.target == kCombatHuman);
  REQUIRE(f.Human().GetActorValues().healthPercentage < 1.f);
  REQUIRE(f.Npc().GetActorValues().healthPercentage == 1.f);
  REQUIRE(f.p.worldState.hosters.count(kCombatNpc) == 0);
  if (f.p.IsConnected(0)) {
    bool sentHealth = false, sentAttack = false;
    for (const auto& sent : f.p.Messages()) {
      auto update = dynamic_cast<ChangeValuesMessage*>(sent.message.get());
      sentHealth |= sent.userId == 0 && update &&
        update->idx == f.Human().GetIdx() && update->data.health.has_value();
      auto animation = dynamic_cast<UpdateAnimationMessage*>(sent.message.get());
      sentAttack |= sent.userId == 0 && animation &&
        animation->idx == f.Npc().GetIdx() && !animation->data.animEventName.empty();
    }
    REQUIRE(sentHealth);
    REQUIRE(sentAttack);
  }
}

TEST_CASE("A server NPC stagger stops movement and attacks and broadcasts reliably",
          "[ServerNpcCombat][PartOne][espm]")
{
  CombatFixture f;
  const auto pos = f.Npc().GetPos();
  REQUIRE(f.Npc().StaggerServerNpc());
  REQUIRE(f.Npc().IsServerNpcStaggered());
  REQUIRE_FALSE(f.Attack());
  REQUIRE(f.damage->calls == 0);
  f.Npc().UpdateServerMovement({ pos.x + 5, pos.y, pos.z }, f.Npc().GetAngle(), 1);
  REQUIRE(f.Npc().GetPos() == pos);
  REQUIRE(f.Npc().GetLastAnimEvent()->animEventName == "staggerStart");
  if (f.p.IsConnected(0)) {
    bool received = false;
    for (const auto& sent : f.p.Messages()) {
      auto animation = dynamic_cast<UpdateAnimationMessage*>(sent.message.get());
      received |= sent.userId == 0 && animation &&
        animation->idx == f.Npc().GetIdx() &&
        animation->data.animEventName == "staggerStart";
    }
    REQUIRE(received);
  }
  REQUIRE_FALSE(f.Human().StaggerServerNpc());
  f.Npc().SetIsDead(true);
  REQUIRE_FALSE(f.Npc().StaggerServerNpc());
  REQUIRE_FALSE(f.Npc().IsServerNpcStaggered());
}

namespace {
// The swing event the last accepted server attack sent, or empty.
std::string SentSwing(CombatFixture& f)
{
  std::string event;
  for (const auto& sent : f.p.Messages()) {
    auto animation = dynamic_cast<UpdateAnimationMessage*>(sent.message.get());
    if (animation && animation->idx == f.Npc().GetIdx())
      event = animation->data.animEventName;
  }
  return event;
}

void GiveRace(MpActor& actor, uint32_t raceId)
{
  Appearance appearance;
  appearance.raceId = raceId;
  actor.SetAppearance(&appearance);
}
}

TEST_CASE("A stale target race does not stop a server NPC from fighting",
          "[ServerNpcCombat][PartOne][espm]")
{
  CombatFixture f;
  const auto original = f.Human().GetRaceId();
  // Simulate an appearance already present in memory before validation.
  GiveRace(f.Human(), 0x040099b8);
  REQUIRE(f.Human().GetAppearance()->raceId == 0x040099b8);
  REQUIRE(f.Human().GetRaceId() == original);
  REQUIRE(f.Attack());
  REQUIRE(f.damage->calls == 1);
  REQUIRE(f.Human().GetActorValues().healthPercentage < 1.f);
}

// Thornswood #6720: creatures, draugr and skeletons were sent "attackStart"
// or "AttackStartH2HRight", which their races do not list, so no swing
// showed while the damage landed.
TEST_CASE("A server NPC swings with an attack its own race lists",
          "[ServerNpcCombat][PartOne][espm]")
{
  CombatFixture f;
  // Within a skeever's unarmed reach.
  f.Human().SetPos({ 0, 10, 0 });
  SECTION("A skeever bites with the skeever's attacks, in turn")
  {
    GiveRace(f.Npc(), 0x13201); // SkeeverRace
    f.Npc().SetEquipment(Equipment());
    const std::set<std::string> skeever = { "attackStart_Attack1",
      "attackStart_Attack2", "attackStart_SkeeverLungeMedium",
      "attackStart_SkeeverLungeShort", "attackStart_SkeeverLungeLong" };
    TimeAttacksOf(f.Npc());
    REQUIRE(f.Attack());
    const auto first = SentSwing(f);
    REQUIRE(skeever.count(first));
    f.p.Messages().clear();
    f.SwingOver();
    REQUIRE(f.Attack());
    const auto second = SentSwing(f);
    REQUIRE(skeever.count(second));
    REQUIRE(second != first);
  }
  SECTION("A draugr with a dagger swings a one-handed draugr attack")
  {
    GiveRace(f.Npc(), 0xd53); // DraugrRace
    TimeAttacksOf(f.Npc());
    REQUIRE(f.Attack());
    const std::set<std::string> oneHanded = { "attackStart1HMSwipe",
      "attackStart1HMX2", "attackStart1HMBackSlash" };
    REQUIRE(oneHanded.count(SentSwing(f)));
  }
  SECTION("An unarmed draugr punches, as its race lists")
  {
    GiveRace(f.Npc(), 0xd53);
    f.Npc().SetEquipment(Equipment());
    TimeAttacksOf(f.Npc());
    REQUIRE(f.Attack());
    REQUIRE(SentSwing(f) == "AttackStartH2HRight");
  }
  SECTION("A Nord keeps the playable races' events")
  {
    GiveRace(f.Npc(), 0x13746); // NordRace
    TimeAttacksOf(f.Npc());
    REQUIRE(f.Attack());
    REQUIRE(SentSwing(f) == "attackStart");
  }
  SECTION("A flame atronach swings its attacks, every one flagged left")
  {
    // Thornswood #10007. Unarmed every hand strikes, so a left attack is a
    // blow; until 23 Dec 2026 none was swung and the atronach never attacked.
    GiveRace(f.Npc(), 0x131f5); // AtronachFlameRace
    f.Npc().SetEquipment(Equipment());
    const std::set<std::string> flame = { "attackStart_R1", "attackStart_L1",
      "attackStart_PowerAttackForward1", "attackStart_PowerAttackForward2" };
    TimeAttacksOf(f.Npc());
    REQUIRE(f.Attack());
    const auto first = SentSwing(f);
    REQUIRE(flame.count(first));
    f.p.Messages().clear();
    f.SwingOver();
    REQUIRE(f.Attack());
    const auto second = SentSwing(f);
    REQUIRE(flame.count(second));
    REQUIRE(second != first);
  }
  SECTION("A dwarven spider swings its rotating attacks, not a power one")
  {
    GiveRace(f.Npc(), 0x131f3); // DwarvenSpiderRace
    f.Npc().SetEquipment(Equipment());
    const std::set<std::string> spider = { "AttackStart_RightState",
      "AttackStart_LeftState", "AttackStart_RightStab", "AttackStart_LeftStab",
      "attackStart_ComboHigh", "attackStart_ComboLow" };
    TimeAttacksOf(f.Npc());
    REQUIRE(f.Attack());
    REQUIRE(spider.count(SentSwing(f)));
  }
  SECTION("An unarmed draugr still punches with its right, which it prefers")
  {
    // Its left punch, AttackStartH2HLeft, is a standard attack unarmed now,
    // but the race lists the people's right punch, which comes first.
    GiveRace(f.Npc(), 0xd53);
    f.Npc().SetEquipment(Equipment());
    TimeAttacksOf(f.Npc());
    for (int i = 0; i < 3; ++i) {
      REQUIRE(f.Attack());
      REQUIRE(SentSwing(f) == "AttackStartH2HRight");
      f.p.Messages().clear();
      f.SwingOver();
    }
  }
  SECTION("A race with no standard attack has no swing, so no blow")
  {
    // Armed, so its reach is the dagger's and only the race refuses.
    GiveRace(f.Npc(), 0xebe18); // SkeletonNecroPriestRace
    REQUIRE_FALSE(f.Attack());
    REQUIRE(f.damage->calls == 0);
    REQUIRE(f.Human().GetActorValues().healthPercentage == 1.f);
    REQUIRE(SentSwing(f).empty());
  }
}

TEST_CASE("Server NPC attacks reject invalid authority and inactive actors",
          "[ServerNpcCombat][PartOne][espm]")
{
  CombatFixture f;
  uint32_t aggressor = kCombatNpc;
  uint32_t target = kCombatHuman;
  SECTION("Uncontrolled NPC") { f.Npc().SetServerControlled(false); }
  SECTION("Human aggressor") { aggressor = kCombatHuman; target = kCombatNpc; }
  SECTION("NPC assigned a human profile after taking authority")
  {
    f.Npc().RegisterProfileId(123);
  }
  SECTION("Missing aggressor") { aggressor = 0xff123456; }
  SECTION("Missing target") { target = 0xff123456; }
  SECTION("Dead aggressor") { f.Npc().SetIsDead(true); }
  SECTION("Dead target") { f.Human().SetIsDead(true); }
  SECTION("Disconnected human target")
  {
    DoDisconnect(f.p, 0);
    REQUIRE(f.Human().GetUserId() == Networking::InvalidUserId);
    REQUIRE_FALSE(f.p.IsConnected(0));
  }
  SECTION("Disabled aggressor") { f.Npc().Disable(); }
  SECTION("Disabled target") { f.Human().Disable(); }
  SECTION("Different cells")
  {
    f.Human().SetCellOrWorld(FormDesc{ 0x1a26f, "Skyrim.esm" });
  }
  SECTION("Melee target outside reach but within the old 4096-unit allowance")
  {
    f.Human().SetPos({ 0, 1000, 0 });
  }
  const auto npcHealth = f.Npc().GetActorValues().healthPercentage;
  const auto humanHealth = f.Human().GetActorValues().healthPercentage;
  const auto previousHit = f.Npc().GetLastHitTime(kCombatHuman);
  REQUIRE_FALSE(f.p.GetActionListener().ServerNpcAttack(aggressor, target));
  REQUIRE(f.Npc().GetActorValues().healthPercentage == npcHealth);
  REQUIRE(f.Human().GetActorValues().healthPercentage == humanHealth);
  REQUIRE(f.Npc().GetLastHitTime(kCombatHuman) == previousHit);
  REQUIRE(f.damage->calls == 0);
}

TEST_CASE("Server combat between NPCs needs no connected humans and protects offline human profiles",
          "[ServerNpcCombat][NpcOfflineTarget][PartOne][espm]")
{
  CombatFixture f;
  constexpr uint32_t targetId = 0xff000101;
  auto target = std::make_unique<MpActor>(
    LocationalData{ { 0, 40, 0 }, {}, FormDesc::Tamriel() },
    f.p.CreateFormCallbacks(), f.Npc().GetBaseId());
  f.p.worldState.AddForm(std::move(target), targetId);
  auto& npcTarget = f.p.worldState.GetFormAt<MpActor>(targetId);
  npcTarget.SetEquipment(Equipment());
  npcTarget.SetPercentages({ 1, 1, 1 });
  npcTarget.SetServerControlled(true);
  bool accepted = true;
  SECTION("Two genuine NPCs can fight with no connected humans") {}
  SECTION("An offline human profile on an NPC base cannot be hurt")
  {
    npcTarget.RegisterProfileId(123);
    accepted = false;
  }
  DoDisconnect(f.p, 0);
  REQUIRE_FALSE(f.p.IsConnected(0));
  REQUIRE(npcTarget.GetUserId() == Networking::InvalidUserId);
  REQUIRE(f.Npc().GetUserId() == Networking::InvalidUserId);
  f.p.Messages().clear();
  const auto health = npcTarget.GetActorValues().healthPercentage;
  REQUIRE(f.p.GetActionListener().ServerNpcAttack(kCombatNpc, targetId) == accepted);
  f.Clock().Advance(std::chrono::milliseconds(600));
  if (accepted) {
    REQUIRE(f.damage->calls == 1);
    REQUIRE(f.damage->last.target == targetId);
    REQUIRE(npcTarget.GetActorValues().healthPercentage < health);
  } else {
    REQUIRE(f.damage->calls == 0);
    REQUIRE(npcTarget.GetActorValues().healthPercentage == health);
  }
  REQUIRE(f.Human().GetActorValues().healthPercentage == 1.f);
}

TEST_CASE("Server NPC attacks reject immediate repeats and recover once the swing is over",
          "[ServerNpcCombat][PartOne][espm]")
{
  CombatFixture f;
  REQUIRE(f.Attack());
  const auto afterFirst = f.Human().GetActorValues().healthPercentage;
  const auto lastHit = f.Npc().GetLastHitTime(kCombatHuman);
  REQUIRE_FALSE(f.Attack());
  REQUIRE(f.Human().GetActorValues().healthPercentage == afterFirst);
  REQUIRE(f.Npc().GetLastHitTime(kCombatHuman) == lastHit);
  REQUIRE(f.damage->calls == 1);
  // Thornswood #8986: the next swing waits for this one's end, not for the
  // weapon speed floor.
  f.SwingOver();
  REQUIRE(f.Attack());
  REQUIRE(f.Human().GetActorValues().healthPercentage < afterFirst);
  REQUIRE(f.damage->calls == 2);
}

TEST_CASE("Server NPC attacks enter the normal directional block pipeline",
          "[ServerNpcCombat][PartOne][espm]")
{
  CombatFixture f;
  bool facingAttacker = true;
  SECTION("Facing attacker blocks") {}
  SECTION("Facing away does not block") { facingAttacker = false; }
  const auto direction = f.Human().GetViewDirection();
  f.Npc().SetPos(f.Human().GetPos() +
    direction * (facingAttacker ? 40.f : -40.f));
  f.Human().SetIsBlockActive(true);
  // Up for a while, so an ordinary block (MpActor::IsBlockJustRaised).
  f.Clock().Advance(std::chrono::seconds(1));
  // The OnHit event carries the server's block, decided before it is sent
  // (Thornswood #1386: the gamemode charges a block's stamina from it).
  struct OnHitListener : FakeListener
  {
    size_t hits = 0;
    bool blocked = false;
    bool OnMpApiEvent(const GameModeEvent& event) override
    {
      if (std::string(event.GetName()) == "onPapyrusEvent:OnHit") {
        const auto args = event.GetAdditionalArguments();
        if (args.second == 7) {
          ++hits;
          blocked = static_cast<bool>(args.first[6]); // abHitBlocked
        }
      }
      return true;
    }
  };
  auto listener = std::make_shared<OnHitListener>();
  f.p.AddListener(listener);
  REQUIRE(f.Attack());
  REQUIRE(listener->hits == 1);
  REQUIRE(listener->blocked == facingAttacker);
  REQUIRE(f.damage->calls == 1);
  REQUIRE(f.damage->last.isHitBlocked == facingAttacker);
  // The dagger's 4 times Hulda's One-Handed 22 (an NPC's 1 + 2 x 0.22,
  // Thornswood #8432). Thornswood #9063: the game's block, not a tenth
  // through: the person blocks with Block 20 and no shield, k = 1.3, so
  // 1.3 x the dagger's 4 x 0.2% + 0.3 = 0.3104 of it is blocked. What lands
  // on a person is times Expert's 1.5.
  constexpr float kHuldaOneHandedMult = 1.44f;
  const float expectedDamage = (facingAttacker ? 4.f * (1.f - 0.3104f) : 4.f) *
    kHuldaOneHandedMult * 1.5f;
  const float expectedHealth = 1.f -
    expectedDamage / GetBaseActorValues(&f.p.worldState, f.Human().GetBaseId(),
      f.Human().GetRaceId(), f.Human().GetTemplateChain()).health;
  REQUIRE_THAT(f.Human().GetActorValues().healthPercentage,
               Catch::Matchers::WithinAbs(expectedHealth, 0.0001f));
}

TEST_CASE("Lethal server NPC attacks use the engine death and notification path",
          "[ServerNpcCombat][PartOne][espm]")
{
  CombatFixture f;
  f.Human().SetPercentages({ 0.0001f, 1, 1 });
  f.p.Messages().clear();
  REQUIRE(f.Attack());
  REQUIRE(f.Human().IsDead());
  bool deathSent = false;
  for (const auto& sent : f.p.Messages()) {
    deathSent |= sent.userId == 0 &&
      dynamic_cast<DeathStateContainerMessage*>(sent.message.get());
  }
  REQUIRE(deathSent);
  const auto calls = f.damage->calls;
  REQUIRE_FALSE(f.Attack());
  REQUIRE(f.damage->calls == calls);
}

TEST_CASE("Spoofed hosted client hits cannot drive server NPC combat",
          "[ServerNpcCombat][PartOne][espm]")
{
  CombatFixture f;
  // Reinstate stale hosting to prove the authority guard, not map erasure.
  f.p.worldState.hosters[kCombatNpc] = kCombatHuman;
  RawMessageData raw;
  raw.userId = 0;
  HitMessage hit;
  hit.data.aggressor = kCombatNpc;
  hit.data.target = 0x14;
  hit.data.source = kDagger;
  f.p.GetActionListener().OnHit(raw, hit);
  REQUIRE(f.Human().GetActorValues().healthPercentage == 1.f);
  REQUIRE(f.damage->calls == 0);
  REQUIRE(f.Npc().GetServerCombatTarget() == 0);
  REQUIRE(f.Attack());
  REQUIRE(f.Human().GetActorValues().healthPercentage < 1.f);
}

TEST_CASE("Successful human hits record a server NPC retaliation target",
          "[ServerNpcCombat][PartOne][espm]")
{
  CombatFixture f;
  f.Arm(f.Human());
  RawMessageData raw;
  raw.userId = 0;
  HitMessage hit;
  hit.data.aggressor = 0x14;
  hit.data.target = kCombatNpc;
  hit.data.source = kDagger;
  REQUIRE(f.Npc().GetServerCombatTarget() == 0);
  f.p.GetActionListener().OnHit(raw, hit);
  REQUIRE(f.Npc().GetActorValues().healthPercentage < 1.f);
  REQUIRE(f.Npc().GetServerCombatTarget() == kCombatHuman);
  REQUIRE(f.Human().GetActorValues().healthPercentage == 1.f);
}

TEST_CASE("Server NPC health and death are replicated to every current observer",
          "[ServerNpcCombat][PartOne][espm]")
{
  CombatFixture f;
  constexpr uint32_t observerId = 0xff000001;
  DoConnect(f.p, 1);
  f.p.CreateActor(observerId, { 0, 20, 0 }, 0, 0x3c);
  f.p.SetUserActor(1, observerId);
  f.Npc().ForceSubscriptionsUpdate();
  for (uint32_t id : { kCombatHuman, observerId }) {
    bool subscribed = false;
    for (const auto* listener : f.Npc().GetActorListeners()) {
      subscribed |= listener->GetFormId() == id;
    }
    REQUIRE(subscribed);
  }
  bool lethal = false;
  SECTION("Nonlethal hit sends reliable health to both humans") {}
  SECTION("Lethal hit sends reliable death and a terminal movement snapshot")
  {
    lethal = true;
    f.Npc().SetPercentages({ 0.0001f, 1, 1 });
    f.Npc().UpdateServerMovement({ 0, 1, 0 }, { 0, 0, 0 }, 60);
  }
  f.Arm(f.Human());
  RawMessageData raw;
  raw.userId = 0;
  HitMessage hit;
  hit.data.aggressor = 0x14;
  hit.data.target = kCombatNpc;
  hit.data.source = kDagger;
  f.p.Messages().clear();
  f.p.GetActionListener().OnHit(raw, hit);
  REQUIRE(f.damage->calls == 1);
  REQUIRE(f.Npc().IsDead() == lethal);
  REQUIRE(f.Npc().GetActorValues().healthPercentage < 1.f);
  for (Networking::UserId user : { 0, 1 }) {
    bool health = false, death = false, terminalMovement = false;
    for (const auto& sent : f.p.Messages()) {
      if (sent.userId != user) continue;
      if (auto change = dynamic_cast<ChangeValuesMessage*>(sent.message.get());
          change && change->idx == f.Npc().GetIdx()) {
        REQUIRE(sent.reliable);
        REQUIRE(change->data.health.has_value());
        health = true;
      }
      if (auto container = dynamic_cast<DeathStateContainerMessage*>(sent.message.get());
          container && container->tIsDead &&
          container->tIsDead->idx == f.Npc().GetIdx()) {
        REQUIRE(sent.reliable);
        REQUIRE(container->tIsDead->dataDump == "true");
        death = true;
      }
      if (auto movement = dynamic_cast<UpdateMovementMessage*>(sent.message.get());
          movement && movement->idx == f.Npc().GetIdx() && movement->data.isDead) {
        REQUIRE(sent.reliable);
        REQUIRE(movement->data.speed == 0.f);
        REQUIRE(movement->data.runMode == "Standing");
        terminalMovement = true;
      }
    }
    if (lethal) {
      REQUIRE(death);
      REQUIRE(terminalMovement);
    } else {
      REQUIRE(health);
    }
  }
  if (lethal) {
    // The death must also survive stream-in; no later AI tick is needed.
    DoConnect(f.p, 2);
    f.p.CreateActor(0xff000002, f.Npc().GetPos(), 0, 0x3c);
    f.p.Messages().clear();
    f.p.SetUserActor(2, 0xff000002);
    bool deadCreate = false, deadSnapshot = false;
    for (const auto& sent : f.p.Messages()) {
      if (sent.userId != 2) continue;
      if (auto create = dynamic_cast<CreateActorMessage*>(sent.message.get());
          create && create->idx == f.Npc().GetIdx()) {
        REQUIRE(create->isDead == true);
        REQUIRE(create->props.isHostedByOther == true);
        deadCreate = true;
      }
      if (auto movement = dynamic_cast<UpdateMovementMessage*>(sent.message.get());
          movement && movement->idx == f.Npc().GetIdx()) {
        REQUIRE(sent.reliable);
        REQUIRE(movement->data.isDead);
        REQUIRE(movement->data.speed == 0.f);
        REQUIRE(movement->data.runMode == "Standing");
        deadSnapshot = true;
      }
    }
    REQUIRE(deadCreate);
    REQUIRE(deadSnapshot);
  }
}

TEST_CASE("Saved empty and removed NPC factions take precedence over base factions after restart",
          "[ServerNpcCombat][NpcFactions][save][espm]")
{
  auto& p = GetPartOne();
  p.worldState.npcEnabled = true;
  p.worldState.npcAllowEssential = true;
  p.worldState.npcAllowCrimeFaction = true;
  constexpr uint32_t huldaId = 0x1a66e;
  auto form = p.worldState.LookupFormById(huldaId);
  REQUIRE(form);
  auto* hulda = form->AsActor();
  REQUIRE(hulda);
  const auto baseFactions = hulda->GetFactions(-128, 127);
  REQUIRE_FALSE(baseFactions.empty());
  std::vector<Faction> expected;
  SECTION("An explicit saved empty list stays empty")
  {
    auto change = hulda->GetChangeForm();
    change.factions = std::vector<Faction>();
    hulda->ApplyChangeForm(change);
  }
  SECTION("Removing every base faction stays empty")
  {
    for (const auto& faction : baseFactions) {
      hulda->RemoveFromFaction(faction.formDesc);
    }
  }
  SECTION("Removing one faction does not restore it or remove its surviving peers")
  {
    hulda->RemoveFromFaction(baseFactions.front().formDesc);
    expected.assign(baseFactions.begin() + 1, baseFactions.end());
  }
  // Exercise the actual save codec, not just a copied in-memory actor.
  const auto serialized = MpChangeForm::ToJson(hulda->GetChangeForm()).dump();
  simdjson::dom::parser parser;
  auto document = parser.parse(serialized).value();
  const auto saved = MpChangeForm::JsonToChangeForm(document);
  REQUIRE(saved.factions.has_value());
  REQUIRE(saved.factions->size() == expected.size());
  auto& recovered = GetPartOne();
  recovered.worldState.npcEnabled = true;
  recovered.worldState.npcAllowEssential = true;
  recovered.worldState.npcAllowCrimeFaction = true;
  recovered.worldState.LoadChangeForm(saved, recovered.CreateFormCallbacks());
  auto recoveredForm = recovered.worldState.LookupFormById(huldaId);
  REQUIRE(recoveredForm);
  auto& restored = *recoveredForm->AsActor();
  const auto after = restored.GetFactions(-128, 127);
  REQUIRE(after.size() == expected.size());
  for (const auto& faction : expected) {
    auto found = std::find_if(after.begin(), after.end(), [&](const auto& entry) {
      return entry.formDesc == faction.formDesc && entry.rank == faction.rank;
    });
    REQUIRE(found != after.end());
  }
  REQUIRE(restored.GetFactions(-128, 127).size() == expected.size());
}

TEST_CASE("Rejected repeated human weapon hits cannot replace a newer retaliation target",
          "[ServerNpcCombat][NpcRetaliation][PartOne][espm]")
{
  CombatFixture f;
  constexpr uint32_t secondHuman = 0xff000001;
  DoConnect(f.p, 1);
  f.p.CreateActor(secondHuman, { 0, 40, 0 }, 180, 0x3c);
  f.p.SetUserActor(1, secondHuman);
  f.Arm(f.Human());
  f.Arm(f.p.worldState.GetFormAt<MpActor>(secondHuman));
  RawMessageData raw;
  raw.userId = 0;
  HitMessage hit;
  hit.data.aggressor = 0x14;
  hit.data.target = kCombatNpc;
  hit.data.source = kDagger;
  f.p.GetActionListener().OnHit(raw, hit);
  REQUIRE(f.Npc().GetServerCombatTarget() == kCombatHuman);
  raw.userId = 1;
  f.p.GetActionListener().OnHit(raw, hit);
  REQUIRE(f.damage->calls == 2);
  REQUIRE(f.Npc().GetServerCombatTarget() == secondHuman);
  const auto health = f.Npc().GetActorValues().healthPercentage;
  // Avoid machine scheduling delays turning the replay into a valid attack.
  f.Human().SetLastHitTime(kCombatNpc, std::chrono::steady_clock::now());
  raw.userId = 0;
  f.p.GetActionListener().OnHit(raw, hit);
  REQUIRE(f.damage->calls == 2);
  REQUIRE(f.Npc().GetActorValues().healthPercentage == health);
  REQUIRE(f.Npc().GetServerCombatTarget() == secondHuman);
}

TEST_CASE("Accepted human retaliation targets clear when they are no longer valid",
          "[ServerNpcCombat][NpcRetaliation][PartOne][espm]")
{
  CombatFixture f;
  f.Arm(f.Human());
  RawMessageData raw;
  raw.userId = 0;
  HitMessage hit;
  hit.data.aggressor = 0x14;
  hit.data.target = kCombatNpc;
  hit.data.source = kDagger;
  f.p.GetActionListener().OnHit(raw, hit);
  REQUIRE(f.damage->calls == 1);
  REQUIRE(f.Npc().GetServerCombatTarget() == kCombatHuman);
  SECTION("Target dies") { f.Human().SetIsDead(true); }
  SECTION("Target is disabled") { f.Human().Disable(); }
  SECTION("Target changes cell")
  {
    f.Human().SetCellOrWorld(FormDesc{ 0x1a26f, "Skyrim.esm" });
  }
  SECTION("Target disconnects") { DoDisconnect(f.p, 0); }
  REQUIRE(f.Npc().GetServerCombatTarget() == 0);
}

TEST_CASE("Accepted equipped spell hits can establish server NPC retaliation",
          "[ServerNpcCombat][NpcRetaliation][SpellHit][PartOne][espm]")
{
  CombatFixture f;
  // Evaluate the real Flames SPEL and its health effects through the formula.
  constexpr uint32_t flames = 0x12fcd;
  const auto lookup = f.p.GetEspm().GetBrowser().LookupById(flames);
  REQUIRE(lookup.rec);
  REQUIRE(espm::Convert<espm::SPEL>(lookup.rec));
  Equipment equipment;
  equipment.leftSpell = flames;
  f.Human().SetEquipment(equipment);
  bool equipped = true;
  SECTION("Accepted equipped spell hit records the human caster") {}
  SECTION("An unequipped spell cannot damage or set retaliation")
  {
    equipped = false;
    f.Human().SetEquipment(Equipment());
  }
  const float health = f.Npc().GetActorValues().healthPercentage;
  RawMessageData raw;
  raw.userId = 0;
  HitMessage hit;
  hit.data.aggressor = 0x14;
  hit.data.target = kCombatNpc;
  hit.data.source = flames;
  REQUIRE(f.Npc().GetServerCombatTarget() == 0);
  f.p.GetActionListener().OnHit(raw, hit);
  if (equipped) {
    REQUIRE(f.Npc().GetActorValues().healthPercentage < health);
    REQUIRE(f.Npc().GetServerCombatTarget() == kCombatHuman);
  } else {
    REQUIRE(f.Npc().GetActorValues().healthPercentage == health);
    REQUIRE(f.Npc().GetServerCombatTarget() == 0);
  }
}

namespace {
struct DeliveryFixture : CombatFixture
{
  static constexpr uint32_t kOtherHuman = 0xff000001;
  static constexpr uint32_t kDisconnectedHuman = 0xff000002;
  static constexpr uint32_t kHostedListener = 0xff000200;

  DeliveryFixture()
  {
    DoConnect(p, 1);
    p.CreateActor(kOtherHuman, { 0, 20, 0 }, 0, 0x3c);
    p.SetUserActor(1, kOtherHuman);
    DoConnect(p, 2);
    p.CreateActor(kDisconnectedHuman, { 0, 30, 0 }, 0, 0x3c);
    p.SetUserActor(2, kDisconnectedHuman);
    DoDisconnect(p, 2);
    REQUIRE_FALSE(p.IsConnected(2));
    auto listener = std::make_unique<MpActor>(
      LocationalData{ { 0, 10, 0 }, {}, FormDesc::Tamriel() },
      p.CreateFormCallbacks(), Npc().GetBaseId());
    p.worldState.AddForm(std::move(listener), kHostedListener);
    auto& hosted = p.worldState.GetFormAt<MpActor>(kHostedListener);
    auto& disconnected = p.worldState.GetFormAt<MpActor>(kDisconnectedHuman);
    p.worldState.hosters[kHostedListener] = kCombatHuman;
    p.worldState.hosters[kDisconnectedHuman] = kCombatHuman;
    REQUIRE(hosted.GetUserId() == Networking::InvalidUserId);
    REQUIRE(disconnected.GetUserId() == Networking::InvalidUserId);
    REQUIRE(hosted.GetActorToSendTo().GetFormId() == kCombatHuman);
    // Keep stale entries in the listener collection to exercise delivery itself.
    for (uint32_t id : { kCombatHuman, kOtherHuman, kDisconnectedHuman, kHostedListener }) {
      auto& observer = p.worldState.GetFormAt<MpActor>(id);
      MpObjectReference::Subscribe(&Npc(), &observer);
      REQUIRE(std::find(Npc().GetActorListeners().begin(),
                        Npc().GetActorListeners().end(), &observer) !=
              Npc().GetActorListeners().end());
    }
    p.Messages().clear();
  }
};

template <class Message, class Predicate>
void CheckDirectDelivery(PartOne& p, Predicate matches, bool reliable,
                         const std::vector<Networking::UserId>& recipients)
{
  std::map<Networking::UserId, size_t> counts;
  for (const auto& sent : p.Messages()) {
    auto message = dynamic_cast<Message*>(sent.message.get());
    if (!message || !matches(*message)) continue;
    CHECK(sent.reliable == reliable);
    ++counts[sent.userId];
  }
  for (const auto& entry : counts) {
    CHECK(std::find(recipients.begin(), recipients.end(), entry.first) !=
          recipients.end());
  }
  for (Networking::UserId recipient : recipients) {
    CHECK(counts[recipient] == 1);
  }
  CHECK(counts[2] == 0);
}
}

TEST_CASE("Ordinary server NPC movement delivers one unreliable snapshot to each connected human",
          "[ServerNpcCombat][NpcDelivery][PartOne][espm]")
{
  DeliveryFixture f;
  const NiPoint3 position{ 1, 0, 0 };
  f.Npc().UpdateServerMovement(position, { 0, 0, 90 }, 60);
  CheckDirectDelivery<UpdateMovementMessage>(f.p, [&](const auto& message) {
    if (message.idx != f.Npc().GetIdx()) return false;
    CHECK(message.data.pos == std::array<float, 3>{ 1, 0, 0 });
    CHECK(message.data.speed == 60);
    return true;
  }, false, { 0, 1 });
}

TEST_CASE("Server NPC health death and attack events deliver reliably without hosted redirects",
          "[ServerNpcCombat][NpcDelivery][PartOne][espm]")
{
  DeliveryFixture f;
  SECTION("Health update reaches each connected human once")
  {
    auto values = f.Npc().GetActorValues();
    values.healthPercentage = 0.75f;
    f.Npc().NetSendChangeValues(values,
      std::vector<espm::ActorValue>{ espm::ActorValue::Health });
    CheckDirectDelivery<ChangeValuesMessage>(f.p, [&](const auto& message) {
      return message.idx == f.Npc().GetIdx();
    }, true, { 0, 1 });
  }
  SECTION("Terminal death and stopped movement reach each connected human once")
  {
    f.Npc().Kill(&f.Human());
    REQUIRE(f.Npc().IsDead());
    CheckDirectDelivery<DeathStateContainerMessage>(f.p, [&](const auto& message) {
      return message.tIsDead && message.tIsDead->idx == f.Npc().GetIdx();
    }, true, { 0, 1 });
    CheckDirectDelivery<UpdateMovementMessage>(f.p, [&](const auto& message) {
      if (message.idx != f.Npc().GetIdx()) return false;
      CHECK(message.data.isDead);
      CHECK(message.data.speed == 0);
      CHECK(message.data.runMode == "Standing");
      return true;
    }, true, { 0, 1 });
  }
  SECTION("Accepted attack animation reaches each connected human once")
  {
    REQUIRE(f.Attack());
    CheckDirectDelivery<UpdateAnimationMessage>(f.p, [&](const auto& message) {
      if (message.idx != f.Npc().GetIdx()) return false;
      CHECK(message.data.animEventName == "attackStart");
      return true;
    }, true, { 0, 1 });
  }
}

// Thornswood #6720: the first blow of a fight came with no swing in any
// game, because the weapon was drawn only after the blow's damage.
TEST_CASE("A sheathed server NPC draws in every game before its first swing",
          "[ServerNpcCombat][NpcDelivery][PartOne][espm]")
{
  DeliveryFixture f;
  f.Npc().SetAnimationVariableBool(
    AnimationVariableBool::kVariable__skymp_isWeapDrawn, false);
  REQUIRE_FALSE(f.Npc().IsWeaponDrawn());
  f.p.Messages().clear();
  REQUIRE_FALSE(f.Attack());
  REQUIRE(f.Npc().IsWeaponDrawn());
  REQUIRE(f.damage->calls == 0);
  REQUIRE(f.Human().GetActorValues().healthPercentage == 1.f);
  CheckDirectDelivery<UpdateMovementMessage>(f.p, [&](const auto& message) {
    if (message.idx != f.Npc().GetIdx()) return false;
    CHECK(message.data.isWeapDrawn);
    return true;
  }, true, { 0, 1 });
  for (const auto& sent : f.p.Messages()) {
    auto animation = dynamic_cast<UpdateAnimationMessage*>(sent.message.get());
    REQUIRE_FALSE((animation && animation->idx == f.Npc().GetIdx()));
  }

  // The swing waits the weapon's swing time after the draw.
  f.p.Messages().clear();
  REQUIRE_FALSE(f.Attack());
  REQUIRE(f.damage->calls == 0);
  REQUIRE(f.p.Messages().empty());

  f.Npc().DrawServerWeapon(std::chrono::steady_clock::now() - std::chrono::seconds(10));
  f.p.Messages().clear();
  REQUIRE(f.Attack());
  REQUIRE(f.damage->calls == 1);
  CheckDirectDelivery<UpdateAnimationMessage>(f.p, [&](const auto& message) {
    return message.idx == f.Npc().GetIdx();
  }, true, { 0, 1 });
}

// Thornswood #7312: server NPCs chased and fled at a walk, and kept their
// weapon out after a fight. Every move was sent "Walking", at most 300 units a
// second, and nothing ever put the weapon away.
TEST_CASE("Server NPCs walk and run at their race's movement type speeds",
          "[ServerNpcCombat][NpcMovement][PartOne][espm]")
{
  CombatFixture f;
  // Hulda is a Nord, and NordRace names no movement type: the Default Object
  // Manager's NPC_Default_MT, forward walk 80.1 and forward run 370.
  const auto speeds = f.Npc().GetServerMovementSpeeds();
  REQUIRE_THAT(speeds.walk, Catch::Matchers::WithinAbs(80.1, 0.01));
  REQUIRE_THAT(speeds.run, Catch::Matchers::WithinAbs(370, 0.01));

  // DraugrRace names its own, DraugrDefault_MT.
  auto& browser = f.p.GetEspm().GetBrowser();
  const auto raceLookup = browser.LookupById(0xd53);
  const auto race = espm::Convert<espm::RACE>(raceLookup.rec);
  REQUIRE(race);
  const auto data = race->GetData(f.p.worldState.GetEspmCache());
  REQUIRE(raceLookup.ToGlobalId(data.walkMovementType) == 0x5f5c8);
  REQUIRE(raceLookup.ToGlobalId(data.runMovementType) == 0x5f5c8);
  const auto movt = espm::Convert<espm::MOVT>(browser.LookupById(0x5f5c8).rec);
  REQUIRE(movt);
  const auto draugr = movt->GetData(f.p.worldState.GetEspmCache());
  REQUIRE_THAT(draugr.forwardWalk, Catch::Matchers::WithinAbs(76.97, 0.01));
  REQUIRE_THAT(draugr.forwardRun, Catch::Matchers::WithinAbs(339.24, 0.01));
}

TEST_CASE("A server NPC moving faster than its walk runs in every game",
          "[ServerNpcCombat][NpcMovement][NpcDelivery][PartOne][espm]")
{
  DeliveryFixture f;
  const auto speeds = f.Npc().GetServerMovementSpeeds();

  f.p.Messages().clear();
  f.Npc().UpdateServerMovement({ 1, 0, 0 }, { 0, 0, 90 }, speeds.walk);
  REQUIRE(f.Npc().GetServerMovementMessage().data.runMode == "Walking");
  CheckDirectDelivery<UpdateMovementMessage>(f.p, [&](const auto& message) {
    if (message.idx != f.Npc().GetIdx()) return false;
    CHECK(message.data.runMode == "Walking");
    CHECK(message.data.speed == speeds.walk);
    return true;
  }, false, { 0, 1 });

  f.p.Messages().clear();
  f.Npc().UpdateServerMovement({ 2, 0, 0 }, { 0, 0, 90 }, speeds.run);
  REQUIRE(f.Npc().GetServerMovementMessage().data.runMode == "Running");
  CheckDirectDelivery<UpdateMovementMessage>(f.p, [&](const auto& message) {
    if (message.idx != f.Npc().GetIdx()) return false;
    CHECK(message.data.runMode == "Running");
    CHECK(message.data.speed == speeds.run);
    return true;
  }, false, { 0, 1 });

  // No faster than its run, and nothing changes when it is asked to be.
  const auto position = f.Npc().GetPos();
  f.p.Messages().clear();
  REQUIRE_THROWS_AS(
    f.Npc().UpdateServerMovement({ 3, 0, 0 }, { 0, 0, 90 }, speeds.run + 1),
    std::invalid_argument);
  REQUIRE(f.Npc().GetPos() == position);
  REQUIRE(f.p.Messages().empty());

  f.Npc().StopServerMovement();
  REQUIRE(f.Npc().GetServerMovementMessage().data.runMode == "Standing");
}

TEST_CASE("A server NPC puts its weapon away in every game when its fight ends",
          "[ServerNpcCombat][NpcMovement][NpcDelivery][PartOne][espm]")
{
  DeliveryFixture f;
  REQUIRE(f.Npc().IsWeaponDrawn());
  f.p.Messages().clear();
  f.Npc().SheatheServerWeapon();
  REQUIRE_FALSE(f.Npc().IsWeaponDrawn());
  REQUIRE_FALSE(f.Npc().GetServerMovementMessage().data.isWeapDrawn);
  CheckDirectDelivery<UpdateMovementMessage>(f.p, [&](const auto& message) {
    if (message.idx != f.Npc().GetIdx()) return false;
    CHECK_FALSE(message.data.isWeapDrawn);
    return true;
  }, true, { 0, 1 });

  // Already away: nothing is sent.
  f.p.Messages().clear();
  f.Npc().SheatheServerWeapon();
  REQUIRE(f.p.Messages().empty());

  // Moving on does not draw it again; the next fight does, before its swing.
  f.Npc().UpdateServerMovement({ 1, 0, 0 }, { 0, 0, 90 },
                               f.Npc().GetServerMovementSpeeds().walk);
  REQUIRE_FALSE(f.Npc().GetServerMovementMessage().data.isWeapDrawn);
  REQUIRE_FALSE(f.Attack());
  REQUIRE(f.Npc().IsWeaponDrawn());

  // Only a living server NPC.
  f.Npc().SetServerControlled(false);
  REQUIRE_THROWS_AS(f.Npc().SheatheServerWeapon(), std::invalid_argument);
}

// Thornswood #9034: a server NPC's state reached each game only as its
// movement message, so nothing could show it sitting, sleeping or working at
// a station.
TEST_CASE("A server NPC sits down and gets up again in every game, and a "
          "later one sees it seated",
          "[ServerNpcCombat][NpcIdle][NpcDelivery][PartOne][espm]")
{
  DeliveryFixture f;
  f.Npc().SheatheServerWeapon();
  f.Npc().StopServerMovement();
  f.p.Messages().clear();
  f.Npc().PlayServerIdle("IdleChairFrontEnter");
  REQUIRE(f.Npc().GetLastAnimEvent());
  REQUIRE(f.Npc().GetLastAnimEvent()->animEventName == "IdleChairFrontEnter");
  const auto seated = f.Npc().GetLastAnimEvent()->numChanges;
  CheckDirectDelivery<UpdateAnimationMessage>(
    f.p,
    [&](const auto& message) {
      if (message.idx != f.Npc().GetIdx())
        return false;
      CHECK(message.data.animEventName == "IdleChairFrontEnter");
      CHECK(message.data.numChanges == seated);
      return true;
    },
    true, { 0, 1 });

  // Somebody who comes near after gets the NPC already seated.
  DoConnect(f.p, 3);
  f.p.CreateActor(0xff000003, f.Npc().GetPos(), 0, 0x3c);
  f.p.Messages().clear();
  f.p.SetUserActor(3, 0xff000003);
  bool created = false;
  for (const auto& sent : f.p.Messages()) {
    auto create = dynamic_cast<CreateActorMessage*>(sent.message.get());
    if (!create || create->idx != f.Npc().GetIdx())
      continue;
    REQUIRE(sent.userId == 3);
    REQUIRE(create->animation);
    REQUIRE(create->animation->animEventName == "IdleChairFrontEnter");
    REQUIRE(create->animation->numChanges == seated);
    created = true;
  }
  REQUIRE(created);

  // Getting up is the next change, so every game plays it.
  f.p.Messages().clear();
  f.Npc().PlayServerIdle("IdleChairFrontExit");
  CheckDirectDelivery<UpdateAnimationMessage>(
    f.p,
    [&](const auto& message) {
      if (message.idx != f.Npc().GetIdx())
        return false;
      CHECK(message.data.animEventName == "IdleChairFrontExit");
      CHECK(message.data.numChanges == seated + 1);
      return true;
    },
    true, { 0, 1, 3 });
}

TEST_CASE(
  "A server NPC idle is refused while it moves, fights or is not the server's",
  "[ServerNpcCombat][NpcIdle][PartOne][espm]")
{
  DeliveryFixture f;
  const auto before = f.Npc().GetLastAnimEvent();
  const auto refused = [&](const std::string& name) {
    f.p.Messages().clear();
    REQUIRE_THROWS_AS(f.Npc().PlayServerIdle(name), std::invalid_argument);
    REQUIRE(f.p.Messages().empty());
    REQUIRE(f.Npc().GetLastAnimEvent().has_value() == before.has_value());
  };

  // Its weapon is out.
  REQUIRE(f.Npc().IsWeaponDrawn());
  refused("IdleChairFrontEnter");

  // It is walking.
  f.Npc().SheatheServerWeapon();
  f.Npc().UpdateServerMovement({ 1, 0, 0 }, { 0, 0, 90 },
                               f.Npc().GetServerMovementSpeeds().walk);
  refused("IdleChairFrontEnter");
  f.Npc().StopServerMovement();

  // Not an animation event's name.
  refused("");
  refused("Idle Chair");
  refused(std::string(65, 'a'));

  // Not the server's.
  f.Npc().SetServerControlled(false);
  refused("IdleChairFrontEnter");
}

TEST_CASE("A disconnected observer receives no later server NPC movement or health events",
          "[ServerNpcCombat][NpcDelivery][PartOne][espm]")
{
  DeliveryFixture f;
  DoDisconnect(f.p, 1);
  auto& stale = f.p.worldState.GetFormAt<MpActor>(DeliveryFixture::kOtherHuman);
  REQUIRE(stale.GetUserId() == Networking::InvalidUserId);
  REQUIRE_FALSE(f.p.IsConnected(1));
  f.p.worldState.hosters[DeliveryFixture::kOtherHuman] = kCombatHuman;
  MpObjectReference::Subscribe(&f.Npc(), &stale);
  f.p.Messages().clear();
  f.Npc().UpdateServerMovement({ 1, 0, 0 }, { 0, 0, 90 }, 60);
  CheckDirectDelivery<UpdateMovementMessage>(f.p, [&](const auto& message) {
    return message.idx == f.Npc().GetIdx();
  }, false, { 0 });
  auto values = f.Npc().GetActorValues();
  values.healthPercentage = 0.5f;
  f.Npc().NetSendChangeValues(values,
    std::vector<espm::ActorValue>{ espm::ActorValue::Health });
  CheckDirectDelivery<ChangeValuesMessage>(f.p, [&](const auto& message) {
    return message.idx == f.Npc().GetIdx();
  }, true, { 0 });
}

TEST_CASE("Stopping server NPC movement reliably preserves position and clears combat for current and late observers",
          "[ServerNpcCombat][NpcDelivery][NpcStop][PartOne][espm]")
{
  DeliveryFixture f;
  f.Npc().UpdateServerMovement({ 1, 0, 0 }, { 0, 0, 90 }, 60);
  f.Npc().RecordServerCombatTarget(kCombatHuman);
  REQUIRE(f.Npc().GetServerMovementMessage().data.speed == 60);
  REQUIRE(f.Npc().GetServerCombatTarget() == kCombatHuman);
  const auto position = f.Npc().GetPos();
  const auto angle = f.Npc().GetAngle();
  f.p.Messages().clear();
  f.Npc().StopServerMovement();
  REQUIRE(f.Npc().GetPos() == position);
  REQUIRE(f.Npc().GetAngle() == angle);
  REQUIRE(f.Npc().IsServerControlled());
  REQUIRE(f.Npc().GetServerCombatTarget() == 0);
  const auto snapshot = f.Npc().GetServerMovementMessage();
  REQUIRE(snapshot.data.speed == 0);
  REQUIRE(snapshot.data.runMode == "Standing");
  CheckDirectDelivery<UpdateMovementMessage>(f.p, [&](const auto& message) {
    if (message.idx != f.Npc().GetIdx()) return false;
    CHECK(message.data.speed == 0);
    CHECK(message.data.runMode == "Standing");
    CHECK(message.data.pos == snapshot.data.pos);
    CHECK(message.data.rot == snapshot.data.rot);
    return true;
  }, true, { 0, 1 });
  // Bind a new observer after the stop, without a subsequent movement tick.
  DoConnect(f.p, 3);
  f.p.CreateActor(0xff000003, position, 0, 0x3c);
  f.p.Messages().clear();
  f.p.SetUserActor(3, 0xff000003);
  CheckDirectDelivery<UpdateMovementMessage>(f.p, [&](const auto& message) {
    if (message.idx != f.Npc().GetIdx()) return false;
    CHECK(message.data.speed == 0);
    CHECK(message.data.runMode == "Standing");
    CHECK(message.data.pos == snapshot.data.pos);
    CHECK(message.data.rot == snapshot.data.rot);
    return true;
  }, true, { 3 });
}

TEST_CASE("Server movement stop rejects human and uncontrolled NPC actors without changes",
          "[ServerNpcCombat][NpcStop][PartOne][espm]")
{
  DeliveryFixture f;
  MpActor* actor = nullptr;
  SECTION("Connected human cannot use the native NPC stop") { actor = &f.Human(); }
  SECTION("An uncontrolled NPC cannot use the native NPC stop")
  {
    f.Npc().SetServerControlled(false);
    actor = &f.Npc();
  }
  REQUIRE(actor);
  const auto position = actor->GetPos();
  const auto angle = actor->GetAngle();
  const auto controlled = actor->IsServerControlled();
  f.p.Messages().clear();
  REQUIRE_THROWS_AS(actor->StopServerMovement(), std::invalid_argument);
  REQUIRE(actor->GetPos() == position);
  REQUIRE(actor->GetAngle() == angle);
  REQUIRE(actor->IsServerControlled() == controlled);
  REQUIRE(f.p.Messages().empty());
}

namespace {
constexpr const char* kRespawnDeadline = "_skympServerRespawnAt";
int64_t EpochMilliseconds()
{
  return std::chrono::duration_cast<std::chrono::milliseconds>(
    std::chrono::system_clock::now().time_since_epoch()).count();
}
int64_t RespawnDeadline(const MpActor& actor)
{
  const auto value = nlohmann::json::parse(
    actor.GetDynamicFields().GetValueDump(kRespawnDeadline));
  if (value.is_null()) return 0;
  REQUIRE(value.is_number_integer());
  return value.get<int64_t>();
}
MpChangeForm DeadServerSave(MpActor& actor, int64_t deadline)
{
  auto saved = actor.GetChangeForm();
  saved.isDead = true;
  saved.actorValues.healthPercentage = 0;
  saved.spawnDelay = 1800;
  saved.dynamicFields.SetValueDump(kRespawnDeadline, std::to_string(deadline));
  return saved;
}
}

TEST_CASE("Restoring a dead server NPC preserves its remaining return deadline",
          "[NpcRespawnPersistence][ServerNpcCombat][save]")
{
  CombatFixture f;
  const auto deadline = EpochMilliseconds() + 300000;
  const auto saved = DeadServerSave(f.Npc(), deadline);
  f.Npc().ApplyChangeForm(saved);
  REQUIRE(f.Npc().IsDead());
  REQUIRE(f.Npc().IsRespawning());
  REQUIRE(RespawnDeadline(f.Npc()) == deadline);
  f.Npc().RespawnWithDelay();
  f.Npc().ApplyChangeForm(saved);
  REQUIRE(RespawnDeadline(f.Npc()) == deadline);
  f.Npc().GetParent()->Tick();
  REQUIRE(f.Npc().IsDead());
  REQUIRE(RespawnDeadline(f.Npc()) == deadline);
}

TEST_CASE("An expired server NPC return deadline resumes on the next tick",
          "[NpcRespawnPersistence][ServerNpcCombat][save]")
{
  CombatFixture f;
  const auto expired = EpochMilliseconds() - 60000;
  f.Npc().ApplyChangeForm(DeadServerSave(f.Npc(), expired));
  f.Npc().GetParent()->Tick();
  REQUIRE_FALSE(f.Npc().IsDead());
  REQUIRE_FALSE(f.Npc().IsRespawning());
  REQUIRE(RespawnDeadline(f.Npc()) == 0);
  const auto before = EpochMilliseconds();
  f.Npc().Kill();
  const auto after = EpochMilliseconds();
  REQUIRE(f.Npc().IsDead());
  REQUIRE(RespawnDeadline(f.Npc()) >= before + 1800000);
  REQUIRE(RespawnDeadline(f.Npc()) <= after + 1800000);
}

TEST_CASE("A legacy dead server NPC receives one persisted return deadline",
          "[NpcRespawnPersistence][ServerNpcCombat][save]")
{
  CombatFixture f;
  auto saved = f.Npc().GetChangeForm();
  saved.isDead = true;
  saved.actorValues.healthPercentage = 0;
  saved.spawnDelay = 1800;
  REQUIRE(saved.dynamicFields.GetValueDump(kRespawnDeadline) == "null");
  const auto before = EpochMilliseconds();
  f.Npc().ApplyChangeForm(saved);
  const auto after = EpochMilliseconds();
  const auto deadline = RespawnDeadline(f.Npc());
  REQUIRE(deadline >= before + 1800000);
  REQUIRE(deadline <= after + 1800000);
  f.Npc().RespawnWithDelay();
  REQUIRE(RespawnDeadline(f.Npc()) == deadline);
}

TEST_CASE("Taking server ownership of a dead NPC invalidates its old return timer",
          "[NpcRespawnPersistence][ServerNpcCombat]")
{
  CombatFixture f;
  f.Npc().SetServerControlled(false);
  f.Npc().SetRespawnTime(0);
  f.Npc().Kill();
  REQUIRE(f.Npc().IsDead());
  REQUIRE(f.Npc().IsRespawning());
  REQUIRE(RespawnDeadline(f.Npc()) == 0);
  f.Npc().SetRespawnTime(1800);
  const auto before = EpochMilliseconds();
  f.Npc().SetServerControlled(true);
  const auto after = EpochMilliseconds();
  REQUIRE(RespawnDeadline(f.Npc()) >= before + 1800000);
  REQUIRE(RespawnDeadline(f.Npc()) <= after + 1800000);
  f.Npc().GetParent()->Tick();
  REQUIRE(f.Npc().IsDead());
  REQUIRE(f.Npc().IsRespawning());
  REQUIRE(f.Npc().IsServerControlled());
}

TEST_CASE("Human respawn retains its existing behavior without an NPC deadline",
          "[NpcRespawnPersistence][ServerNpcCombat]")
{
  CombatFixture f;
  f.Human().SetRespawnTime(0);
  f.Human().Kill();
  REQUIRE(f.Human().IsDead());
  REQUIRE(RespawnDeadline(f.Human()) == 0);
  f.Human().GetParent()->Tick();
  REQUIRE_FALSE(f.Human().IsDead());
  REQUIRE(RespawnDeadline(f.Human()) == 0);
}

namespace {
constexpr const char* kNpcLifeGeneration = "_skympNpcLifeGeneration";
int64_t NpcLifeGeneration(const MpActor& actor)
{
  const auto value = nlohmann::json::parse(
    actor.GetDynamicFields().GetValueDump(kNpcLifeGeneration));
  if (value.is_null()) return 0;
  REQUIRE(value.is_number_integer());
  return value.get<int64_t>();
}
}

TEST_CASE("Server NPC life generation advances exactly once per real resurrection",
          "[NpcLifeGeneration][ServerNpcCombat]")
{
  CombatFixture f;
  REQUIRE(NpcLifeGeneration(f.Npc()) == 0);
  f.Npc().Respawn(false);
  REQUIRE(NpcLifeGeneration(f.Npc()) == 0);
  f.Npc().Kill();
  REQUIRE(f.Npc().IsDead());
  REQUIRE(NpcLifeGeneration(f.Npc()) == 0);
  f.Npc().Kill();
  REQUIRE(NpcLifeGeneration(f.Npc()) == 0);
  f.Npc().Respawn(false);
  REQUIRE_FALSE(f.Npc().IsDead());
  REQUIRE(NpcLifeGeneration(f.Npc()) == 1);
  f.Npc().Respawn(false);
  REQUIRE(NpcLifeGeneration(f.Npc()) == 1);
  f.Npc().Kill();
  REQUIRE(NpcLifeGeneration(f.Npc()) == 1);
  f.Npc().Respawn(false);
  REQUIRE(NpcLifeGeneration(f.Npc()) == 2);
}

TEST_CASE("NPC life generation survives the save codec and fresh world restoration",
          "[NpcLifeGeneration][ServerNpcCombat][save]")
{
  CombatFixture f;
  f.Npc().Kill();
  f.Npc().Respawn(false);
  REQUIRE(NpcLifeGeneration(f.Npc()) == 1);
  const auto serialized = MpChangeForm::ToJson(f.Npc().GetChangeForm()).dump();
  simdjson::dom::parser parser;
  auto document = parser.parse(serialized).value();
  const auto saved = MpChangeForm::JsonToChangeForm(document);
  WorldState recovered;
  recovered.AttachEspm(&f.p.GetEspm(), [] { return FormCallbacks::DoNothing(); });
  recovered.npcEnabled = true;
  recovered.npcAllowEssential = true;
  recovered.npcAllowCrimeFaction = true;
  recovered.LoadChangeForm(saved, FormCallbacks::DoNothing());
  auto& restored = recovered.GetFormAt<MpActor>(kCombatNpc);
  REQUIRE(restored.IsServerControlled());
  REQUIRE_FALSE(restored.IsDead());
  REQUIRE(NpcLifeGeneration(restored) == 1);
  restored.Respawn(false);
  REQUIRE(NpcLifeGeneration(restored) == 1);
  restored.Kill();
  restored.Respawn(false);
  REQUIRE(NpcLifeGeneration(restored) == 2);
}

TEST_CASE("Human and client owned NPC resurrection do not create server life generations",
          "[NpcLifeGeneration][ServerNpcCombat]")
{
  CombatFixture f;
  MpActor* actor = nullptr;
  SECTION("Connected human") { actor = &f.Human(); }
  SECTION("NPC without server ownership")
  {
    f.Npc().SetServerControlled(false);
    actor = &f.Npc();
  }
  REQUIRE(actor);
  actor->Kill();
  REQUIRE(actor->IsDead());
  actor->Respawn(false);
  REQUIRE_FALSE(actor->IsDead());
  REQUIRE(actor->GetDynamicFields().GetValueDump(kNpcLifeGeneration) == "null");
}

TEST_CASE("Server NPC difficulty tiers expose scaled maximum health without changing percentages",
          "[NpcDifficulty][ServerNpcCombat]")
{
  CombatFixture f;
  const float baseline = f.Npc().GetBaseValues().health;
  const float humanBaseline = f.Human().GetBaseValues().health;
  REQUIRE(baseline > 0);
  REQUIRE(f.Npc().GetNpcDifficultyTier() == 0);
  const std::array<float, 6> health = { 1.f, 1.f, 1.25f, 1.5f, 2.f, 2.5f };
  for (int tier = 0; tier <= 5; ++tier) {
    f.Npc().SetNpcDifficultyTier(tier);
    REQUIRE(f.Npc().GetNpcDifficultyTier() == tier);
    REQUIRE_THAT(f.Npc().GetBaseValues().health,
                 Catch::Matchers::WithinAbs(baseline * health[tier], 0.001));
    REQUIRE(f.Npc().GetActorValues().healthPercentage == 1.f);
    REQUIRE(f.Human().GetBaseValues().health == humanBaseline);
  }
}

TEST_CASE("Difficulty tier validation is atomic and restricted to server owned NPCs",
          "[NpcDifficulty][ServerNpcCombat]")
{
  CombatFixture f;
  f.Npc().SetNpcDifficultyTier(3);
  const auto health = f.Npc().GetBaseValues().health;
  REQUIRE_THROWS(f.Npc().SetNpcDifficultyTier(-1));
  REQUIRE_THROWS(f.Npc().SetNpcDifficultyTier(6));
  REQUIRE(f.Npc().GetNpcDifficultyTier() == 3);
  REQUIRE(f.Npc().GetBaseValues().health == health);
  REQUIRE_THROWS(f.Human().SetNpcDifficultyTier(4));
  REQUIRE(f.Human().GetDynamicFields().GetValueDump("_skympNpcDifficultyTier") == "null");
  f.Npc().SetServerControlled(false);
  const auto prior = f.Npc().GetDynamicFields().GetValueDump("_skympNpcDifficultyTier");
  REQUIRE_THROWS(f.Npc().SetNpcDifficultyTier(4));
  REQUIRE(f.Npc().GetDynamicFields().GetValueDump("_skympNpcDifficultyTier") == prior);
}

TEST_CASE("NPC difficulty tier survives save serialization and fresh world restoration",
          "[NpcDifficulty][ServerNpcCombat][save]")
{
  CombatFixture f;
  f.Npc().SetNpcDifficultyTier(4);
  const auto health = f.Npc().GetBaseValues().health;
  const auto serialized = MpChangeForm::ToJson(f.Npc().GetChangeForm()).dump();
  simdjson::dom::parser parser;
  auto document = parser.parse(serialized).value();
  const auto saved = MpChangeForm::JsonToChangeForm(document);
  REQUIRE(saved.dynamicFields.GetValueDump("_skympNpcDifficultyTier") == "4");
  WorldState recovered;
  recovered.AttachEspm(&f.p.GetEspm(), [] { return FormCallbacks::DoNothing(); });
  recovered.LoadChangeForm(saved, FormCallbacks::DoNothing());
  auto& restored = recovered.GetFormAt<MpActor>(kCombatNpc);
  REQUIRE(restored.IsServerControlled());
  REQUIRE(restored.GetNpcDifficultyTier() == 4);
  REQUIRE_THAT(restored.GetBaseValues().health, Catch::Matchers::WithinAbs(health, 0.001));
}

TEST_CASE("Native NPC weapon and spell damage receive exactly one difficulty multiplier",
          "[NpcDifficulty][ServerNpcCombat][espm]")
{
  CombatFixture f;
  HitData weapon;
  weapon.aggressor = kCombatNpc;
  weapon.target = kCombatHuman;
  weapon.source = kDagger;
  SpellCastData spell;
  spell.spell = 0x12fcd;
  const auto weaponBaseline = f.p.CalculateDamage(f.Npc(), f.Human(), weapon);
  const auto spellBaseline = f.p.CalculateDamage(f.Npc(), f.Human(), spell);
  const auto humanWeapon = f.p.CalculateDamage(f.Human(), f.Npc(), weapon);
  const auto humanSpell = f.p.CalculateDamage(f.Human(), f.Npc(), spell);
  REQUIRE(weaponBaseline > 0);
  REQUIRE(spellBaseline > 0);
  const std::array<float, 6> damage = { 1.f, 1.f, 1.1f, 1.2f, 1.35f, 1.5f };
  for (int tier = 0; tier <= 5; ++tier) {
    f.Npc().SetNpcDifficultyTier(tier);
    REQUIRE_THAT(f.p.CalculateDamage(f.Npc(), f.Human(), weapon),
      Catch::Matchers::WithinAbs(weaponBaseline * damage[tier], 0.001));
    REQUIRE_THAT(f.p.CalculateDamage(f.Npc(), f.Human(), spell),
      Catch::Matchers::WithinAbs(spellBaseline * damage[tier], 0.001));
    REQUIRE_THAT(f.p.CalculateDamage(f.Human(), f.Npc(), weapon),
      Catch::Matchers::WithinAbs(humanWeapon, 0.001));
    REQUIRE_THAT(f.p.CalculateDamage(f.Human(), f.Npc(), spell),
      Catch::Matchers::WithinAbs(humanSpell, 0.001));
  }
  f.Npc().SetServerControlled(false);
  REQUIRE_THAT(f.p.CalculateDamage(f.Npc(), f.Human(), weapon),
    Catch::Matchers::WithinAbs(weaponBaseline, 0.001));
  REQUIRE_THAT(f.p.CalculateDamage(f.Npc(), f.Human(), spell),
    Catch::Matchers::WithinAbs(spellBaseline, 0.001));
}

TEST_CASE("Incoming human dagger and Flames hits use the scaled NPC health denominator",
          "[NpcDifficulty][ServerNpcCombat][PartOne][espm]")
{
  const std::array<float, 6> health = { 1.f, 1.f, 1.25f, 1.5f, 2.f, 2.5f };
  for (const auto source : { kDagger, uint32_t(0x12fcd) }) {
    for (int tier = 0; tier <= 5; ++tier) {
      CombatFixture f;
      const auto baselineHealth = f.Npc().GetBaseValues().health;
      f.Npc().SetNpcDifficultyTier(tier);
      f.Npc().SetEquipment(Equipment());
      float damage = 0;
      if (source == kDagger) {
        f.Arm(f.Human());
        HitData hit;
        hit.aggressor = kCombatHuman; hit.target = kCombatNpc; hit.source = source;
        damage = f.p.CalculateDamage(f.Human(), f.Npc(), hit);
      } else {
        Equipment equipment;
        equipment.leftSpell = source;
        f.Human().SetEquipment(equipment);
        SpellCastData spell;
        spell.spell = source;
        damage = f.p.CalculateDamage(f.Human(), f.Npc(), spell);
      }
      REQUIRE(damage > 0);
      RawMessageData raw;
      raw.userId = 0;
      HitMessage hit;
      hit.data.aggressor = 0x14; hit.data.target = kCombatNpc; hit.data.source = source;
      f.p.GetActionListener().OnHit(raw, hit);
      const float expected = 1.f - damage / (baselineHealth * health[tier]);
      REQUIRE_THAT(f.Npc().GetActorValues().healthPercentage,
                   Catch::Matchers::WithinAbs(expected, 0.00001));
    }
  }
}

TEST_CASE("Server NPC tier damage reaches the authoritative attack and health replication pipeline",
          "[NpcDifficulty][ServerNpcCombat][NpcDelivery]")
{
  CombatFixture f;
  HitData hit;
  hit.aggressor = kCombatNpc; hit.target = kCombatHuman; hit.source = kDagger;
  const auto baseline = f.p.CalculateDamage(f.Npc(), f.Human(), hit);
  const auto health = f.Human().GetBaseValues().health;
  f.Npc().SetNpcDifficultyTier(4);
  REQUIRE(f.Attack());
  const auto expected = 1.f - baseline * 1.35f / health;
  REQUIRE_THAT(f.Human().GetActorValues().healthPercentage,
               Catch::Matchers::WithinAbs(expected, 0.00001));
  bool delivered = false;
  for (const auto& sent : f.p.Messages()) {
    const auto values = dynamic_cast<ChangeValuesMessage*>(sent.message.get());
    if (sent.userId == 0 && values && values->idx == f.Human().GetIdx() && values->data.health) {
      delivered = true;
      REQUIRE(sent.reliable);
      REQUIRE_THAT(*values->data.health, Catch::Matchers::WithinAbs(expected, 0.00001));
    }
  }
  REQUIRE(delivered);
}

TEST_CASE("Late NPC observers receive tier maximum health with the current health percentage",
          "[NpcDifficulty][ServerNpcCombat][NpcDelivery]")
{
  CombatFixture f;
  const auto baseline = f.Npc().GetBaseValues().health;
  f.Npc().SetNpcDifficultyTier(4);
  f.Npc().SetPercentages({ 0.375f, 1.f, 1.f });
  CreateActorMessage properties;
  f.Npc().VisitProperties(properties, VisitPropertiesMode::All);
  REQUIRE(properties.props.health.has_value());
  REQUIRE(properties.props.healthPercentage.has_value());
  REQUIRE_THAT(*properties.props.health, Catch::Matchers::WithinAbs(baseline * 2.f, 0.001));
  REQUIRE(*properties.props.healthPercentage == 0.375f);
  REQUIRE(f.Npc().GetActorValues().healthPercentage == 0.375f);

  constexpr uint32_t observerId = 0xff000001;
  const auto position = f.Npc().GetPos();
  const auto cell = f.Npc().GetCellOrWorld().ToFormId(f.p.worldState.espmFiles);
  DoConnect(f.p, 1);
  f.p.CreateActor(observerId, position, 0, cell);
  f.p.Messages().clear();
  f.p.SetUserActor(1, observerId);
  bool received = false;
  for (const auto& sent : f.p.Messages()) {
    const auto create = dynamic_cast<CreateActorMessage*>(sent.message.get());
    if (sent.userId != 1 || !create || create->idx != f.Npc().GetIdx()) continue;
    received = true;
    REQUIRE(std::any_of(create->customPropsJsonDumps.begin(),
                        create->customPropsJsonDumps.end(),
                        [](const CustomPropsEntry& prop) {
                          return prop.propName == "serverNpcHealth" &&
                            prop.propValueJsonDump == "true";
                        }));
    REQUIRE(create->props.health.has_value());
    REQUIRE(create->props.healthPercentage.has_value());
    REQUIRE_THAT(*create->props.health, Catch::Matchers::WithinAbs(baseline * 2.f, 0.001));
    REQUIRE(*create->props.healthPercentage == 0.375f);
  }
  REQUIRE(received);
}

TEST_CASE("Malformed persisted NPC difficulty cannot narrow into a valid tier",
          "[NpcMalformedPrivateFields][NpcDifficulty][ServerNpcCombat]")
{
  CombatFixture f;
  std::string invalid;
  SECTION("Oversized unsigned value wraps to tier zero") { invalid = "4294967296"; }
  SECTION("Oversized unsigned value wraps to tier two") { invalid = "4294967298"; }
  SECTION("Oversized negative value wraps to tier zero") { invalid = "-4294967296"; }
  SECTION("Fractional tier") { invalid = "2.5"; }
  SECTION("String tier") { invalid = "\"2\""; }
  f.Npc().SetPropertyValueDump("_skympNpcDifficultyTier", invalid, false, false);
  REQUIRE_THROWS(f.Npc().GetNpcDifficultyTier());
  REQUIRE_THROWS(f.Npc().GetBaseValues());
}

TEST_CASE("Malformed life generation fails before sending resurrection state",
          "[NpcMalformedPrivateFields][NpcLifeGeneration][ServerNpcCombat][NpcDelivery]")
{
  CombatFixture f;
  f.Npc().Kill();
  REQUIRE(f.Npc().IsDead());
  std::string invalid;
  SECTION("Fractional generation") { invalid = "0.5"; }
  SECTION("Boolean generation") { invalid = "true"; }
  SECTION("Unsigned generation cannot narrow into a signed value") { invalid = "18446744073709551615"; }
  SECTION("String generation") { invalid = "\"bad\""; }
  SECTION("Negative generation") { invalid = "-1"; }
  SECTION("Generation cannot advance beyond JS safe integer") { invalid = "9007199254740991"; }
  f.Npc().SetPropertyValueDump("_skympNpcLifeGeneration", invalid, false, false);
  f.p.Messages().clear();
  REQUIRE_THROWS(f.Npc().Respawn(false));
  CHECK(f.Npc().IsDead());
  CHECK(f.p.Messages().empty());
}

TEST_CASE("An asynchronous saved death deadline replaces an already pending return timer",
          "[NpcDeadlineReplacement][NpcRespawnPersistence][ServerNpcCombat][save]")
{
  CombatFixture f;
  auto& placedNpc = f.p.worldState.GetFormAt<MpActor>(0x1a66e);
  placedNpc.SetRespawnTime(0);
  placedNpc.SetServerControlled(true);
  placedNpc.Kill();
  REQUIRE(placedNpc.IsDead());
  REQUIRE(placedNpc.IsRespawning());
  const auto deadline = EpochMilliseconds() + 300000;
  f.p.worldState.LoadChangeForm(DeadServerSave(placedNpc, deadline),
                               FormCallbacks::DoNothing());
  REQUIRE(RespawnDeadline(placedNpc) == deadline);
  f.p.worldState.Tick();
  CHECK(placedNpc.IsDead());
  CHECK(RespawnDeadline(placedNpc) == deadline);
}

TEST_CASE("Server NPC save restoration preserves authoritative percentages with scaled base stats",
          "[NpcPercentagePersistence][NpcDifficulty][ServerNpcCombat][save]")
{
  CombatFixture f;
  f.Npc().SetNpcDifficultyTier(4);
  f.Npc().SetPercentages({ 0.375f, 0.25f, 0.125f });
  const auto scaledHealth = f.Npc().GetBaseValues().health;
  bool dead = false;
  SECTION("A wounded living NPC retains all three percentages") {}
  SECTION("A waiting dead NPC retains zero health and its deadline")
  {
    dead = true;
    f.Npc().SetRespawnTime(1800);
    f.Npc().Kill();
    REQUIRE(f.Npc().IsDead());
    REQUIRE(f.Npc().GetActorValues().healthPercentage == 0.f);
  }
  const auto expected = f.Npc().GetActorValues();
  const auto deadline = RespawnDeadline(f.Npc());
  const auto serialized = MpChangeForm::ToJson(f.Npc().GetChangeForm()).dump();
  simdjson::dom::parser parser;
  auto document = parser.parse(serialized).value();
  const auto saved = MpChangeForm::JsonToChangeForm(document);
  REQUIRE(saved.actorValues.healthPercentage == expected.healthPercentage);
  WorldState recovered;
  recovered.AttachEspm(&f.p.GetEspm(), [] { return FormCallbacks::DoNothing(); });
  recovered.LoadChangeForm(saved, FormCallbacks::DoNothing());
  auto& restored = recovered.GetFormAt<MpActor>(kCombatNpc);
  CHECK(restored.IsServerControlled());
  CHECK(restored.IsDead() == dead);
  CHECK(restored.GetNpcDifficultyTier() == 4);
  CHECK_THAT(restored.GetBaseValues().health,
             Catch::Matchers::WithinAbs(scaledHealth, 0.001));
  CHECK(restored.GetActorValues().healthPercentage == expected.healthPercentage);
  CHECK(restored.GetActorValues().magickaPercentage == expected.magickaPercentage);
  CHECK(restored.GetActorValues().staminaPercentage == expected.staminaPercentage);
  CHECK(RespawnDeadline(restored) == deadline);
  if (dead) {
    recovered.Tick();
    CHECK(restored.IsDead());
    CHECK(restored.GetActorValues().healthPercentage == 0.f);
  }
}

TEST_CASE("An unsafe saved NPC return deadline is rejected before scheduling",
          "[NpcRespawnPersistence][NpcMalformedPrivateFields][ServerNpcCombat]")
{
  CombatFixture f;
  auto& npc = f.p.worldState.GetFormAt<MpActor>(0x1a66e);
  npc.SetServerControlled(true);
  auto saved = DeadServerSave(npc, 0);
  saved.dynamicFields.SetValueDump("_skympServerRespawnAt", "9223372036854775807");
  REQUIRE_THROWS(npc.ApplyChangeForm(saved));
  REQUIRE(npc.IsDead());
  REQUIRE_FALSE(npc.IsRespawning());
  f.p.worldState.Tick();
  REQUIRE(npc.IsDead());
}

TEST_CASE("The server's own NPC movement never asks for a save on a timer",
          "[ServerNpcCombat][Save]")
{
  // Thornswood #3180: every walking server NPC's change form was rewritten
  // each 30 seconds, about 5,000 files per server twice a minute with nobody
  // on, because UpdateServerMovement took the player's movement mode, which
  // saves once its last save is 30 seconds old.
  using Mode = ChangeFormGuard::Mode;
  for (bool locationSaveDue : { false, true }) {
    CHECK(MpObjectReference::SaveModeFor(locationSaveDue,
                                         SetPosMode::CalledByServerMovement) ==
          Mode::NoRequestSave);
  }
  // A player's movement keeps its 30-second save, and any other move saves.
  CHECK(MpObjectReference::SaveModeFor(
          true, SetPosMode::CalledByUpdateMovement) == Mode::RequestSave);
  CHECK(MpObjectReference::SaveModeFor(
          false, SetPosMode::CalledByUpdateMovement) == Mode::NoRequestSave);
  CHECK(MpObjectReference::SaveModeFor(false, SetPosMode::Other) ==
        Mode::RequestSave);
}

// THORNSWOOD (Thornswood #9179, the dungeon port): a dungeon's own health
// and damage multipliers on one of its NPCs, on top of its difficulty tier.
TEST_CASE("NPC combat stats multiply the tier's health and damage and clear "
          "with null",
          "[NpcCombatStats][ServerNpcCombat][MechanicsPackage][espm]")
{
  CombatFixture f;
  HitData weapon;
  weapon.aggressor = kCombatNpc;
  weapon.target = kCombatHuman;
  weapon.source = kDagger;
  f.Npc().SetNpcDifficultyTier(3);
  const auto health = f.Npc().GetBaseValues().health;
  const auto blow = f.p.CalculateDamage(f.Npc(), f.Human(), weapon);
  REQUIRE(blow > 0);
  f.Npc().SetNpcCombatStats(
    nlohmann::json{ { "healthMultiplier", 2 }, { "damageMultiplier", 0.5 } });
  REQUIRE(f.Npc().GetNpcCombatStats() == std::pair<float, float>{ 2.f, 0.5f });
  REQUIRE_THAT(f.Npc().GetBaseValues().health,
               Catch::Matchers::WithinAbs(health * 2, 0.001));
  REQUIRE_THAT(f.p.CalculateDamage(f.Npc(), f.Human(), weapon),
               Catch::Matchers::WithinAbs(blow * 0.5, 0.001));
  f.Npc().SetNpcCombatStats(nullptr);
  REQUIRE(f.Npc().GetNpcCombatStats() == std::pair<float, float>{ 1.f, 1.f });
  REQUIRE_THAT(f.Npc().GetBaseValues().health,
               Catch::Matchers::WithinAbs(health, 0.001));
  f.Npc().SetNpcDifficultyTier(0);
}

TEST_CASE("NPC combat stats refuse people, unknown keys and values out of "
          "range without a change",
          "[NpcCombatStats][ServerNpcCombat][MechanicsPackage]")
{
  CombatFixture f;
  f.Npc().SetNpcCombatStats(nlohmann::json{ { "healthMultiplier", 3 } });
  const auto saved =
    f.Npc().GetDynamicFields().GetValueDump("_skympNpcCombatStats");
  REQUIRE_THROWS(f.Npc().SetNpcCombatStats(nlohmann::json{ { "speed", 2 } }));
  REQUIRE_THROWS(
    f.Npc().SetNpcCombatStats(nlohmann::json{ { "healthMultiplier", 1000 } }));
  REQUIRE_THROWS(
    f.Npc().SetNpcCombatStats(nlohmann::json{ { "damageMultiplier", 0 } }));
  REQUIRE_THROWS(f.Npc().SetNpcCombatStats(nlohmann::json::array()));
  REQUIRE(f.Npc().GetDynamicFields().GetValueDump(
            "_skympNpcCombatStats") == saved);
  REQUIRE_THROWS(
    f.Human().SetNpcCombatStats(nlohmann::json{ { "healthMultiplier", 2 } }));
  f.Npc().SetNpcCombatStats(nullptr);
}

TEST_CASE("An NPC's own health takes the place of its record's and its "
          "tier's (Thornswood #8615)",
          "[NpcCombatStats][ServerNpcCombat][8615]")
{
  CombatFixture f;
  const auto health = f.Npc().GetBaseValues().health;
  f.Npc().SetNpcDifficultyTier(4);
  f.Npc().SetNpcCombatStats(
    nlohmann::json{ { "health", 24 }, { "damageMultiplier", 2 } });
  REQUIRE(f.Npc().GetBaseValues().health == 24.f);
  REQUIRE(f.Npc().GetMaximumValues().health == 24.f);
  REQUIRE(f.Npc().GetNpcCombatStats() == std::pair<float, float>{ 1.f, 2.f });

  REQUIRE_THROWS(f.Npc().SetNpcCombatStats(nlohmann::json{ { "health", 0 } }));
  REQUIRE_THROWS(
    f.Npc().SetNpcCombatStats(nlohmann::json{ { "health", "24" } }));
  REQUIRE_THROWS(f.Npc().SetNpcCombatStats(
    nlohmann::json{ { "health", 24 }, { "healthMultiplier", 2 } }));
  REQUIRE(f.Npc().GetBaseValues().health == 24.f);

  f.Npc().SetNpcCombatStats(nullptr);
  REQUIRE_THAT(f.Npc().GetBaseValues().health,
               Catch::Matchers::WithinAbs(health * 2, 0.001));
  f.Npc().SetNpcDifficultyTier(0);
}

TEST_CASE("Realm combat rules scale both native damage paths without changing healing or NPC tiers",
          "[CombatRules][ServerNpcCombat][espm]")
{
  CombatFixture f;
  auto& world = f.p.worldState;
  const auto previous = world.GetCombatRuleOverrides();
  struct RestoreRules {
    WorldState& world;
    WorldState::CombatRuleOverrides previous;
    ~RestoreRules() { world.SetCombatRuleOverrides(previous); }
  } restore{world, previous};
  world.SetCombatRuleOverrides({});
  HitData weapon;
  weapon.source = kDagger;
  SpellCastData attack;
  attack.spell = 0x12fcd; // Flames
  SpellCastData healing;
  healing.spell = 0x12fcc;
  const auto pvp = f.p.CalculateDamage(f.Human(), f.Human(), weapon);
  const auto pvn = f.p.CalculateDamage(f.Human(), f.Npc(), weapon);
  const auto nvp = f.p.CalculateDamage(f.Npc(), f.Human(), weapon);
  const auto nvn = f.p.CalculateDamage(f.Npc(), f.Npc(), weapon);
  const auto pvpSpell = f.p.CalculateDamage(f.Human(), f.Human(), attack);
  const auto pvnSpell = f.p.CalculateDamage(f.Human(), f.Npc(), attack);
  const auto nvpSpell = f.p.CalculateDamage(f.Npc(), f.Human(), attack);
  REQUIRE(pvp > 0.f);
  REQUIRE(pvn > 0.f);
  REQUIRE(nvp > 0.f);
  REQUIRE(pvpSpell > 0.f);
  REQUIRE(pvnSpell > 0.f);
  REQUIRE(nvpSpell > 0.f);
  REQUIRE(f.p.CalculateDamage(f.Human(), f.Human(), healing) == 0.f);
  world.SetCombatRuleOverrides({50.f, 125.f, 150.f, 100.f});
  CHECK(f.p.CalculateDamage(f.Human(), f.Human(), weapon) == Catch::Approx(pvp * 0.5f));
  CHECK(f.p.CalculateDamage(f.Human(), f.Npc(), weapon) == Catch::Approx(pvn * 1.25f));
  CHECK(f.p.CalculateDamage(f.Npc(), f.Human(), weapon) == Catch::Approx(nvp * 1.5f));
  CHECK(f.p.CalculateDamage(f.Npc(), f.Npc(), weapon) == Catch::Approx(nvn));
  CHECK(f.p.CalculateDamage(f.Human(), f.Human(), attack) == Catch::Approx(pvpSpell * 0.5f));
  CHECK(f.p.CalculateDamage(f.Human(), f.Npc(), attack) == Catch::Approx(pvnSpell * 1.25f));
  CHECK(f.p.CalculateDamage(f.Npc(), f.Human(), attack) == Catch::Approx(nvpSpell * 1.5f));
  CHECK(f.p.CalculateDamage(f.Human(), f.Human(), healing) == 0.f);
  f.Npc().SetNpcDifficultyTier(5);
  CHECK(f.p.CalculateDamage(f.Npc(), f.Human(), weapon) == Catch::Approx(nvp * 1.5f * 1.5f));
  CHECK(f.p.CalculateDamage(f.Npc(), f.Human(), attack) == Catch::Approx(nvpSpell * 1.5f * 1.5f));
  REQUIRE_THROWS(world.SetCombatRuleOverrides({0.f, 100.f, 100.f, -1.f}));
  CHECK(world.GetCombatRuleOverrides().playerToPlayer == 50.f);
  world.SetCombatRuleOverrides({0.f, 125.f, 150.f, 100.f});
  CHECK(f.p.CalculateDamage(f.Human(), f.Human(), weapon) == 0.f);
  CHECK(f.p.CalculateDamage(f.Human(), f.Human(), attack) == 0.f);
  CHECK(f.p.CalculateDamage(f.Human(), f.Npc(), weapon) == Catch::Approx(pvn * 1.25f));
  world.SetCombatRuleOverrides({});
  CHECK(f.p.CalculateDamage(f.Human(), f.Human(), weapon) == Catch::Approx(pvp));
  CHECK(f.p.CalculateDamage(f.Human(), f.Human(), attack) == Catch::Approx(pvpSpell));
}

// Thornswood #8986, #9000, #9553. A server NPC swung again as soon as the
// weapon speed floor allowed and its blow landed as the swing started; a
// frostbite spider's bites run 1.17 to 1.5 s and strike at 0.53 to 0.9 s
// (Skyrim - Animations.bsa, read on the box on 22 Dec 2026).
TEST_CASE("A race names its behaviour graphs for each sex",
          "[ServerNpcCombat][AttackTimings][espm]")
{
  auto& p = GetPartOne();
  const auto race = espm::Convert<espm::RACE>(
    p.GetEspm().GetBrowser().LookupById(0x13746).rec); // NordRace
  REQUIRE(race);
  const auto data = race->GetData(p.worldState.GetEspmCache());
  REQUIRE(data.maleBehaviorGraph == "Actors\\Character\\DefaultMale.hkx");
  REQUIRE(data.femaleBehaviorGraph == "Actors\\Character\\DefaultFemale.hkx");
  // Hulda is a Nord woman.
  CombatFixture f;
  REQUIRE(ActorCombatValues::IsFemale(f.Npc()));
  REQUIRE(ActorCombatValues::BehaviorGraph(f.Npc()) ==
          "Actors\\Character\\DefaultFemale.hkx");
}

TEST_CASE("An attack timing table is read whole or not at all",
          "[ServerNpcCombat][AttackTimings]")
{
  AttackTimings timings;
  timings.Replace(nlohmann::json::parse(R"({
    "Actors/FrostbiteSpider/FrostbiteSpiderProject.hkx": {
      "attackStart_Bite1": { "any": { "length": 1.1667, "hits": [0.6333], "speed": "clip" } },
      "AttackStart_ComboChop": { "any": { "length": 1.6667, "hits": [0.6, 0.9667], "speed": "clip" } }
    },
    "Actors/Character/DefaultMale.hkx": {
      "attackStart": {
        "fists": { "length": 1.0833, "hits": [0.533], "speed": "weapon" },
        "sword": { "length": 1.287, "hits": [0.367], "speed": "weapon" },
        "greatsword": { "length": 2.0, "hits": [0.8], "speed": "weapon" }
      }
    }
  })"));
  const auto bite =
    timings.Find("actors\\frostbitespider\\frostbitespiderproject.hkx",
                 "ATTACKSTART_BITE1", "dagger");
  REQUIRE(bite);
  REQUIRE(bite->length == Catch::Approx(1.1667f));
  REQUIRE(bite->hits == std::vector<float>{ 0.6333f });
  REQUIRE_FALSE(bite->atWeaponSpeed);
  REQUIRE(timings.Find("Actors\\FrostbiteSpider\\FrostbiteSpiderProject.hkx",
                       "attackStart_ComboChop", "fists")->hits.size() == 2);
  REQUIRE_FALSE(
    timings.Find("Actors\\Troll\\TrollProject.hkx", "attackStart", "fists"));
  // The people's graph swings each weapon its own way, at the weapon's
  // speed; a hand it has no row for has no swing.
  const auto sword = timings.Find("Actors\\Character\\DefaultMale.hkx",
                                  "attackStart", "sword");
  REQUIRE(sword);
  REQUIRE(sword->length == Catch::Approx(1.287f));
  REQUIRE(sword->atWeaponSpeed);
  REQUIRE(timings.Find("Actors\\Character\\DefaultMale.hkx", "attackStart",
                       "greatsword")->hits == std::vector<float>{ 0.8f });
  REQUIRE_FALSE(
    timings.Find("Actors\\Character\\DefaultMale.hkx", "attackStart", "bow"));
  const char* bad = GENERATE(
    R"([])", R"({"p": []})", R"({"p": {"e": {}}})",
    R"({"p": {"e": {"length": 1, "hits": [], "speed": "clip"}}})",
    R"({"p": {"e": {"any": {"length": 0, "hits": [], "speed": "clip"}}}})",
    R"({"p": {"e": {"any": {"length": 1, "hits": [1.5], "speed": "clip"}}}})",
    R"({"p": {"e": {"any": {"length": 1, "hits": [0.6, 0.3], "speed": "clip"}}}})",
    R"({"p": {"e": {"any": {"length": 1, "speed": "clip"}}}})",
    R"({"p": {"e": {"any": {"length": 1, "hits": []}}}})",
    R"({"p": {"e": {"any": {"length": 1, "hits": [], "speed": "fast"}}}})",
    R"({"p": {"e": {"claws": {"length": 1, "hits": [], "speed": "clip"}}}})",
    R"({"p": {"e": {"any": {"length": 1, "hits": [], "speed": "clip"}},
              "E": {"any": {"length": 1, "hits": [], "speed": "clip"}}}})");
  CAPTURE(bad);
  REQUIRE_THROWS(timings.Replace(nlohmann::json::parse(bad)));
  // The table before is kept.
  REQUIRE(timings.Find("actors\\frostbitespider\\frostbitespiderproject.hkx",
                       "attackstart_bite1", "fists"));
}

TEST_CASE("A server NPC's blow lands at its attack's hit frame and the next "
          "swing waits for the attack's end",
          "[ServerNpcCombat][AttackTimings][PartOne][espm]")
{
  CombatFixture f;
  TimeAttacksOf(f.Npc(), 1.1667f, 0.6333f);
  auto& clock = f.Clock();
  REQUIRE(f.p.GetActionListener().ServerNpcAttack(kCombatNpc, kCombatHuman));
  // The swing shows at once; its blow has not landed.
  REQUIRE(SentSwing(f) == "attackStart");
  REQUIRE(f.damage->calls == 0);
  REQUIRE(f.Human().GetActorValues().healthPercentage == 1.f);
  clock.Advance(std::chrono::milliseconds(620));
  REQUIRE(f.damage->calls == 0);
  clock.Advance(std::chrono::milliseconds(20));
  REQUIRE(f.damage->calls == 1);
  REQUIRE(f.Human().GetActorValues().healthPercentage < 1.f);
  // Until the attack is over no other swing starts, however long the weapon
  // speed floor (0.59 s for an iron dagger) has passed.
  clock.Advance(std::chrono::milliseconds(500));
  REQUIRE_FALSE(f.p.GetActionListener().ServerNpcAttack(kCombatNpc, kCombatHuman));
  clock.Advance(std::chrono::milliseconds(30));
  REQUIRE(f.p.GetActionListener().ServerNpcAttack(kCombatNpc, kCombatHuman));
  clock.Advance(std::chrono::milliseconds(640));
  REQUIRE(f.damage->calls == 2);
}

TEST_CASE("Every blow of a server NPC's attack lands, each at its hit frame",
          "[ServerNpcCombat][AttackTimings][PartOne][espm]")
{
  CombatFixture f;
  // Two blows 0.37 s apart, as a frostbite spider's Attack_ComboChop: closer
  // than the weapon speed floor a client's hits are held to.
  const auto graph = ActorCombatValues::BehaviorGraph(f.Npc());
  nlohmann::json table;
  table[graph]["attackStart"]["any"] = { { "length", 1.6667 },
                                         { "hits", { 0.6, 0.9667 } },
                                         { "speed", "clip" } };
  f.p.worldState.attackTimings.Replace(table);
  auto& clock = f.Clock();
  REQUIRE(f.p.GetActionListener().ServerNpcAttack(kCombatNpc, kCombatHuman));
  clock.Advance(std::chrono::milliseconds(610));
  REQUIRE(f.damage->calls == 1);
  const auto afterFirst = f.Human().GetActorValues().healthPercentage;
  clock.Advance(std::chrono::milliseconds(370));
  REQUIRE(f.damage->calls == 2);
  REQUIRE(f.Human().GetActorValues().healthPercentage < afterFirst);
}

TEST_CASE("A server NPC's blow does not land when its swing is broken or its "
          "target is gone",
          "[ServerNpcCombat][AttackTimings][PartOne][espm]")
{
  CombatFixture f;
  auto& clock = f.Clock();
  REQUIRE(f.p.GetActionListener().ServerNpcAttack(kCombatNpc, kCombatHuman));
  SECTION("Staggered before the hit frame") { REQUIRE(f.Npc().StaggerServerNpc()); }
  SECTION("Killed before the hit frame") { f.Npc().SetIsDead(true); }
  SECTION("The target stepped out of reach") { f.Human().SetPos({ 0, 1000, 0 }); }
  SECTION("The target went to another cell")
  {
    f.Human().SetCellOrWorld(FormDesc{ 0x1a26f, "Skyrim.esm" });
  }
  SECTION("The target died first") { f.Human().SetIsDead(true); }
  clock.Advance(std::chrono::milliseconds(600));
  REQUIRE(f.damage->calls == 0);
}

TEST_CASE("A server NPC swings the row for the weapon in its hand, at the "
          "weapon's speed",
          "[ServerNpcCombat][AttackTimings][PartOne][espm]")
{
  CombatFixture f;
  // The people's attackStart as the game plays it: a dagger's swing is the
  // one-handed swing, 1.287 s with its blow at 0.367 s at speed 1. An iron
  // dagger's speed is 1.3, so it swings that in 0.99 s, its blow at 0.282 s.
  const auto graph = ActorCombatValues::BehaviorGraph(f.Npc());
  nlohmann::json table;
  table[graph]["attackStart"]["dagger"] = {
    { "length", 1.287 }, { "hits", { 0.367 } }, { "speed", "weapon" }
  };
  table[graph]["attackStart"]["greatsword"] = {
    { "length", 2.0 }, { "hits", { 0.8 } }, { "speed", "weapon" }
  };
  f.p.worldState.attackTimings.Replace(table);
  const auto dagger = espm::GetData<espm::WEAP>(kDagger, &f.p.worldState).weapDNAM;
  REQUIRE(dagger);
  REQUIRE(dagger->speed == Catch::Approx(1.3f));
  auto& clock = f.Clock();
  REQUIRE(f.p.GetActionListener().ServerNpcAttack(kCombatNpc, kCombatHuman));
  clock.Advance(std::chrono::milliseconds(270));
  REQUIRE(f.damage->calls == 0);
  clock.Advance(std::chrono::milliseconds(20));
  REQUIRE(f.damage->calls == 1);
  clock.Advance(std::chrono::milliseconds(680));
  REQUIRE_FALSE(f.p.GetActionListener().ServerNpcAttack(kCombatNpc, kCombatHuman));
  clock.Advance(std::chrono::milliseconds(30));
  REQUIRE(f.p.GetActionListener().ServerNpcAttack(kCombatNpc, kCombatHuman));
}

TEST_CASE("A server NPC with a bow in melee bashes",
          "[ServerNpcCombat][AttackTimings][PartOne][espm]")
{
  CombatFixture f;
  constexpr uint32_t kHuntingBow = 0x13985;
  f.Npc().AddItem(kHuntingBow, 1);
  Inventory::ExtraData extra;
  extra.worn_ = true;
  Equipment equipment;
  equipment.inv.entries.emplace_back(kHuntingBow, 1, extra);
  f.Npc().SetEquipment(equipment);
  TimeAttacksOf(f.Npc());
  REQUIRE(f.p.GetActionListener().ServerNpcAttack(kCombatNpc, kCombatHuman));
  // The people's bash, not their attackStart, which with a bow in hand
  // draws the bow and strikes nothing.
  REQUIRE(SentSwing(f) == "bashStart");
  f.Clock().Advance(std::chrono::milliseconds(600));
  REQUIRE(f.damage->calls == 1);
  REQUIRE(f.damage->last.isBashAttack);
}

TEST_CASE("A server NPC swings only the attacks its graph times",
          "[ServerNpcCombat][AttackTimings][PartOne][espm]")
{
  // Thornswood #10007. A skeever lists five attacks; with only one of them
  // timed it swings that one every time, instead of drawing an untimed one
  // and never swinging again.
  CombatFixture f;
  f.Human().SetPos({ 0, 10, 0 });
  GiveRace(f.Npc(), 0x13201); // SkeeverRace
  f.Npc().SetEquipment(Equipment());
  nlohmann::json events = nlohmann::json::object();
  events[AttackTimings::Key("attackStart_SkeeverLungeShort")]
        [AttackTimings::kAnyHand] = { { "length", 1.0 },
                                      { "hits", nlohmann::json::array({ 0.5 }) },
                                      { "speed", "clip" } };
  nlohmann::json table = nlohmann::json::object();
  table[ActorCombatValues::BehaviorGraph(f.Npc())] = events;
  f.p.worldState.attackTimings.Replace(table);
  for (int i = 0; i < 3; ++i) {
    REQUIRE(f.Attack());
    REQUIRE(SentSwing(f) == "attackStart_SkeeverLungeShort");
    f.p.Messages().clear();
    f.SwingOver();
  }
}

TEST_CASE("A server NPC with no timing for its attack does not swing",
          "[ServerNpcCombat][AttackTimings][PartOne][espm]")
{
  CombatFixture f;
  f.p.worldState.attackTimings.Replace(nlohmann::json::object());
  REQUIRE_FALSE(f.p.GetActionListener().ServerNpcAttack(kCombatNpc, kCombatHuman));
  REQUIRE(SentSwing(f).empty());
  f.Clock().Advance(std::chrono::milliseconds(2000));
  REQUIRE(f.damage->calls == 0);
}

// Thornswood #10192. A server NPC shoots its bow: the draw, the arrow let go
// at the target, and the hit, which the target's own game reports.
namespace {
constexpr uint32_t kShotBow = 0x13985;        // Hunting Bow
constexpr uint32_t kShotIronArrow = 0x1397d;  // 8 damage
constexpr uint32_t kShotSteelArrow = 0x1397f; // 10 damage
constexpr uint32_t kShotSteelBolt = 0x2000bb3; // Dawnguard.esm, a crossbow's

struct ShotFixture : CombatFixture
{
  // The most a shot can be held once drawn (fCombatRangedAttackHoldTimeMax).
  static constexpr std::chrono::milliseconds kLongestHold{ 1500 };

  ShotFixture()
  {
    Npc().AddItem(kShotBow, 1);
    Npc().AddItem(kShotSteelArrow, 20);
    HoldBow();
    Time();
    Human().SetPos({ 0, 1000, 0 });
    Npc().ForceSubscriptionsUpdate();
    p.Messages().clear();
  }
  void HoldBow(uint32_t ammo = kShotSteelArrow)
  {
    Inventory::ExtraData extra;
    extra.worn_ = true;
    Equipment equipment;
    equipment.inv.entries.emplace_back(kShotBow, 1, extra);
    if (ammo) equipment.inv.entries.emplace_back(ammo, 20, extra);
    Npc().SetEquipment(equipment);
  }
  // Drawn after 1 s, and the arrow gone at once; a release runs 0.5 s.
  void Time()
  {
    const auto row = [](float length, float hit) {
      return nlohmann::json{ { "bow",
                               { { "length", length },
                                 { "hits", nlohmann::json::array({ hit }) },
                                 { "speed", "clip" } } } };
    };
    nlohmann::json table;
    table[ActorCombatValues::BehaviorGraph(Npc())] = {
      { "bowAttackStart", row(1.f, 0.3f) }, { "attackRelease", row(0.5f, 0.f) }
    };
    p.worldState.attackTimings.Replace(table);
  }
  uint32_t Shoot(uint32_t target = kCombatHuman)
  {
    return p.GetActionListener().ServerNpcShoot(kCombatNpc, target);
  }
  // The attack events sent of the NPC since the messages were last cleared.
  std::vector<AnimationData> Sent()
  {
    std::vector<AnimationData> events;
    for (const auto& sent : p.Messages()) {
      auto animation =
        dynamic_cast<UpdateAnimationMessage*>(sent.message.get());
      if (animation && animation->idx == Npc().GetIdx()) {
        events.push_back(animation->data);
      }
    }
    return events;
  }
  // The person's game says the NPC's arrow hit them.
  void Report(nlohmann::json change = nlohmann::json::object())
  {
    nlohmann::json data{ { "aggressor", kCombatNpc },
                         { "isBashAttack", false },
                         { "isHitBlocked", false },
                         { "isPowerAttack", true },
                         { "isSneakAttack", true },
                         { "projectile", 0x34181 },
                         { "source", kShotBow },
                         { "target", 0x14 } };
    data.update(change);
    DoMessage(p, 0, nlohmann::json{ { "t", MsgType::OnHit }, { "data", data } });
  }
};
}

TEST_CASE("A server NPC draws its bow and lets an arrow go at its target",
          "[ServerNpcCombat][ServerNpcShot][PartOne][espm]")
{
  ShotFixture f;
  REQUIRE(ActionListener::GetServerNpcShotRange(f.Npc()) == 2000.f);
  const auto takes = f.Shoot();
  // 1 s to draw, 0.25 to 1.5 s held, 0.5 s to let go.
  REQUIRE(takes >= 1750);
  REQUIRE(takes <= 3000);
  REQUIRE(f.Sent().size() == 1);
  REQUIRE(f.Sent()[0].animEventName == "bowAttackStart");
  REQUIRE_FALSE(f.Sent()[0].aimedAt);
  // Asked again meanwhile, it is still at this shot.
  f.Clock().Advance(std::chrono::milliseconds(100));
  const auto left = f.Shoot();
  REQUIRE(left > 0);
  REQUIRE(left <= takes - 100);
  REQUIRE(f.Sent().size() == 1);
  // Never before the bow is drawn and held a moment.
  f.Clock().Advance(std::chrono::milliseconds(1100));
  REQUIRE(f.Sent().size() == 1);
  f.Clock().Advance(f.kLongestHold);
  REQUIRE(f.Sent().size() == 2);
  REQUIRE(f.Sent()[1].animEventName == "attackRelease");
  REQUIRE(f.Sent()[1].numChanges == f.Sent()[0].numChanges + 1);
  REQUIRE(f.Sent()[1].aimedAt == kCombatHuman);
  // Somebody coming near later is not told to aim a shot that is over.
  REQUIRE(f.Npc().GetLastAnimEvent()->animEventName == "attackRelease");
  REQUIRE_FALSE(f.Npc().GetLastAnimEvent()->aimedAt);
  // Nobody is hurt by the server's word alone.
  f.Clock().Advance(std::chrono::seconds(5));
  REQUIRE(f.damage->calls == 0);
  // And it may shoot again.
  REQUIRE(f.Shoot() >= 1750);
}

TEST_CASE("An arrow a server NPC shot hits once, when the person's game says so",
          "[ServerNpcCombat][ServerNpcShot][PartOne][espm]")
{
  ShotFixture f;
  // Nothing was shot yet.
  f.Report();
  REQUIRE(f.damage->calls == 0);
  REQUIRE(f.Shoot());
  f.Report();
  REQUIRE(f.damage->calls == 0);
  f.Clock().Advance(std::chrono::seconds(1) + f.kLongestHold);

  SECTION("The hit is a plain shot of that bow, whatever else it claims")
  {
    f.Report({ { "attackEvent", "attackPowerStartForward" } });
    REQUIRE(f.damage->calls == 1);
    REQUIRE(f.damage->last.aggressor == kCombatNpc);
    REQUIRE(f.damage->last.target == kCombatHuman);
    REQUIRE(f.damage->last.source == kShotBow);
    REQUIRE_FALSE(f.damage->last.isBashAttack);
    REQUIRE_FALSE(f.damage->last.isPowerAttack);
    REQUIRE_FALSE(f.damage->last.isSneakAttack);
    REQUIRE_FALSE(f.damage->last.attackEvent);
    REQUIRE(f.Human().GetActorValues().healthPercentage < 1.f);
    // One arrow, one hit.
    f.Report();
    REQUIRE(f.damage->calls == 1);
  }
  SECTION("It counts the arrow's damage and the bow's")
  {
    f.Report();
    const float steel = 1.f - f.Human().GetActorValues().healthPercentage;
    f.Human().SetPercentages({ 1, 1, 1 });
    f.HoldBow(0);
    f.Npc().NoteServerShot(kShotBow, f.Clock().now + std::chrono::seconds(1));
    f.Report();
    const float bare = 1.f - f.Human().GetActorValues().healthPercentage;
    REQUIRE(bare > 0.f);
    REQUIRE(steel > bare * 1.5f);
  }
  SECTION("Only of the weapon that shot") { f.Report({ { "source", kDagger } }); REQUIRE(f.damage->calls == 0); }
  SECTION("Only a shot, not a bash") { f.Report({ { "isBashAttack", true } }); REQUIRE(f.damage->calls == 0); }
  SECTION("Only of themselves, not of another actor")
  {
    f.Report({ { "target", 0x1a66e } });
    REQUIRE(f.damage->calls == 0);
  }
  SECTION("Not long after the arrow is gone")
  {
    f.Clock().Advance(std::chrono::seconds(60));
    f.Report();
    REQUIRE(f.damage->calls == 0);
  }
}

TEST_CASE("A server NPC's shot ends with a stagger, and its arrow goes at nobody when the target is gone",
          "[ServerNpcCombat][ServerNpcShot][PartOne][espm]")
{
  ShotFixture f;
  REQUIRE(f.Shoot());
  f.p.Messages().clear();
  SECTION("Staggered over the draw")
  {
    REQUIRE(f.Npc().StaggerServerNpc());
    f.Clock().Advance(std::chrono::seconds(5));
    REQUIRE(f.Sent().size() == 1);
    REQUIRE(f.Sent()[0].animEventName == "staggerStart");
  }
  SECTION("The target died meanwhile")
  {
    f.Human().SetIsDead(true);
    f.Clock().Advance(std::chrono::seconds(5));
    REQUIRE(f.Sent().size() == 1);
    REQUIRE(f.Sent()[0].animEventName == "attackRelease");
    REQUIRE_FALSE(f.Sent()[0].aimedAt);
  }
  f.Report();
  REQUIRE(f.damage->calls == 0);
}

TEST_CASE("A server NPC without a shot to make does not begin one",
          "[ServerNpcCombat][ServerNpcShot][PartOne][espm]")
{
  ShotFixture f;
  SECTION("No arrows") { f.HoldBow(0); REQUIRE(ActionListener::GetServerNpcShotRange(f.Npc()) == 0.f); }
  SECTION("Bolts do not fit a bow")
  {
    f.Npc().AddItem(kShotSteelBolt, 5);
    f.HoldBow(kShotSteelBolt);
    REQUIRE(ActionListener::GetServerNpcShotRange(f.Npc()) == 0.f);
  }
  SECTION("A dagger in hand") { f.Arm(f.Npc()); }
  SECTION("No draw in the attack timings") { TimeAttacksOf(f.Npc()); }
  SECTION("Too far off") { f.Human().SetPos({ 0, 2100, 0 }); }
  SECTION("Dead target") { f.Human().SetIsDead(true); }
  SECTION("Not the server's NPC") { f.Npc().SetServerControlled(false); }
  f.p.Messages().clear();
  REQUIRE(f.Shoot() == 0);
  REQUIRE(f.Sent().empty());
}

TEST_CASE("A server NPC gets its bow out before it draws",
          "[ServerNpcCombat][ServerNpcShot][PartOne][espm]")
{
  ShotFixture f;
  f.Npc().SheatheServerWeapon();
  f.p.Messages().clear();
  REQUIRE(f.Shoot() == 1500);
  REQUIRE(f.Npc().IsWeaponDrawn());
  const auto wait = f.Shoot();
  REQUIRE(wait > 0);
  REQUIRE(wait <= 1500);
  REQUIRE(f.Sent().empty());
  f.Npc().DrawServerWeapon(std::chrono::steady_clock::now() - std::chrono::seconds(2));
  REQUIRE(f.Shoot() >= 1750);
  REQUIRE(f.Sent().size() == 1);
}

TEST_CASE("A server NPC's arrow at another NPC lands after its flight",
          "[ServerNpcCombat][ServerNpcShot][PartOne][espm]")
{
  ShotFixture f;
  constexpr uint32_t targetId = 0xff000101;
  // Near enough that no archer's scatter misses.
  f.p.worldState.AddForm(
    std::make_unique<MpActor>(
      LocationalData{ { 0, 200, 0 }, {}, FormDesc::Tamriel() },
      f.p.CreateFormCallbacks(), f.Npc().GetBaseId()),
    targetId);
  auto& target = f.p.worldState.GetFormAt<MpActor>(targetId);
  target.SetPercentages({ 1, 1, 1 });
  target.SetServerControlled(true);
  REQUIRE(f.Shoot(targetId));
  f.Clock().Advance(std::chrono::milliseconds(1200));
  REQUIRE(f.damage->calls == 0);
  f.Clock().Advance(f.kLongestHold);
  REQUIRE(f.Sent().back().aimedAt == targetId);
  f.Clock().Advance(std::chrono::milliseconds(100));
  REQUIRE(f.damage->calls == 1);
  REQUIRE(f.damage->last.target == targetId);
  REQUIRE(f.damage->last.source == kShotBow);
  REQUIRE_FALSE(f.damage->last.isBashAttack);
  REQUIRE(target.GetActorValues().healthPercentage < 1.f);
}

TEST_CASE("An NPC with a bow wears the best arrows it carries for it",
          "[ServerNpcCombat][ServerNpcShot][PartOne][espm]")
{
  ShotFixture f;
  f.Npc().SetInventory(Inventory());
  f.Npc().SetEquipment(Equipment());
  const auto worn = [&](MpActor& actor) {
    std::set<uint32_t> ids;
    for (const auto& entry : actor.GetEquipment().inv.entries) {
      if (entry.GetWorn() != Inventory::Worn::None) ids.insert(entry.baseId);
    }
    return ids;
  };
  SECTION("Arrows for a bow, never bolts")
  {
    f.Npc().AddItem(kShotBow, 1);
    f.Npc().AddItem(kShotIronArrow, 30);
    f.Npc().AddItem(kShotSteelArrow, 12);
    f.Npc().AddItem(kShotSteelBolt, 9);
    f.Npc().EquipBestWeapon();
    REQUIRE(worn(f.Npc()) == std::set<uint32_t>{ kShotBow, kShotSteelArrow });
    // Again, as the next start does.
    f.Npc().EquipBestWeapon();
    REQUIRE(worn(f.Npc()) == std::set<uint32_t>{ kShotBow, kShotSteelArrow });
    REQUIRE(f.Npc().GetEquipment().inv.GetItemCount(kShotSteelArrow) == 12);
  }
  SECTION("Bolts for a crossbow")
  {
    constexpr uint32_t kCrossbow = 0x2000801;
    f.Npc().AddItem(kCrossbow, 1);
    f.Npc().AddItem(kShotSteelArrow, 12);
    f.Npc().AddItem(kShotSteelBolt, 9);
    f.Npc().EquipBestWeapon();
    REQUIRE(worn(f.Npc()) == std::set<uint32_t>{ kCrossbow, kShotSteelBolt });
  }
  SECTION("None with a blade in hand")
  {
    f.Npc().AddItem(kDagger, 1);
    f.Npc().AddItem(kShotSteelArrow, 12);
    f.Npc().EquipBestWeapon();
    REQUIRE(worn(f.Npc()) == std::set<uint32_t>{ kDagger });
  }
}

// Until 28 Dec 2026 the saved form replaced what Init had put in its hands, so
// every archer saved before NPCs wore their arrows kept a bow with none on it.
TEST_CASE("An archer saved without its arrows on wears them once it is loaded",
          "[ServerNpcCombat][ServerNpcShot][PartOne][espm]")
{
  ShotFixture f;
  f.HoldBow(0);
  REQUIRE(ActionListener::GetServerNpcShotRange(f.Npc()) == 0.f);
  const auto saved = f.Npc().GetChangeForm();
  f.Npc().ApplyChangeForm(saved);
  REQUIRE(ActionListener::GetServerNpcShotRange(f.Npc()) == 2000.f);
  REQUIRE(f.Npc().GetEquipment().inv.GetItemCount(kShotBow) == 1);
  REQUIRE(f.Npc().GetEquipment().inv.GetItemCount(kShotSteelArrow) == 20);
  REQUIRE(f.Npc().GetInventory().GetItemCount(kShotSteelArrow) ==
          saved.inv.GetItemCount(kShotSteelArrow));

  // A person comes back in what they had on, a bow with no arrows too.
  Inventory::ExtraData worn;
  worn.worn_ = true;
  Equipment bowOnly;
  bowOnly.inv.entries.emplace_back(kShotBow, 1, worn);
  f.Human().AddItem(kShotBow, 1);
  f.Human().AddItem(kShotSteelArrow, 20);
  f.Human().SetEquipment(bowOnly);
  f.Human().ApplyChangeForm(f.Human().GetChangeForm());
  REQUIRE(f.Human().GetEquipment().inv.GetItemCount(kShotBow) == 1);
  REQUIRE(f.Human().GetEquipment().inv.GetItemCount(kShotSteelArrow) == 0);
}

// Until 28 Dec 2026 an archer kept the bow in its hands whatever came near,
// and struck with it for next to nothing, with an axe in its pack.
TEST_CASE("An archer takes its blade in reach of somebody and its bow again after",
          "[ServerNpcCombat][ServerNpcShot][PartOne][espm]")
{
  ShotFixture f;
  auto& listener = f.p.GetActionListener();
  const auto holds = [&](uint32_t baseId) {
    return f.Npc().GetEquipment().inv.GetItemCount(baseId) > 0;
  };
  const auto onlyBow = [&] {
    Inventory pack;
    pack.AddItem(kShotBow, 1);
    pack.AddItem(kShotSteelArrow, 20);
    f.Npc().SetInventory(pack);
    f.HoldBow();
  };

  SECTION("Both, and nothing left behind")
  {
    onlyBow();
    f.Npc().AddItem(kDagger, 1);
    REQUIRE(ActionListener::HasServerNpcSpareBlade(f.Npc()));
    REQUIRE(ActionListener::GetServerNpcSpareShotRange(f.Npc()) == 0.f);

    REQUIRE(listener.ServerNpcSwapWeapon(kCombatNpc));
    REQUIRE(holds(kDagger));
    REQUIRE_FALSE(holds(kShotBow));
    REQUIRE_FALSE(holds(kShotSteelArrow));
    REQUIRE_FALSE(ActionListener::HasServerNpcSpareBlade(f.Npc()));
    REQUIRE(ActionListener::GetServerNpcShotRange(f.Npc()) == 0.f);
    REQUIRE(ActionListener::GetServerNpcSpareShotRange(f.Npc()) == 2000.f);

    REQUIRE(listener.ServerNpcSwapWeapon(kCombatNpc));
    REQUIRE(holds(kShotBow));
    REQUIRE(holds(kShotSteelArrow));
    REQUIRE_FALSE(holds(kDagger));
    REQUIRE(ActionListener::GetServerNpcShotRange(f.Npc()) == 2000.f);
  }
  SECTION("Never in the middle of a shot")
  {
    onlyBow();
    f.Npc().AddItem(kDagger, 1);
    const auto takes = f.Shoot();
    REQUIRE(f.Sent().size() == 1);
    REQUIRE_FALSE(listener.ServerNpcSwapWeapon(kCombatNpc));
    REQUIRE(holds(kShotBow));
    f.Clock().Advance(std::chrono::milliseconds(takes));
    REQUIRE(listener.ServerNpcSwapWeapon(kCombatNpc));
  }
  SECTION("An archer with no blade keeps its bow")
  {
    onlyBow();
    REQUIRE_FALSE(ActionListener::HasServerNpcSpareBlade(f.Npc()));
    REQUIRE_FALSE(listener.ServerNpcSwapWeapon(kCombatNpc));
    REQUIRE(holds(kShotBow));
  }
  SECTION("No arrows, no bow to go back to")
  {
    onlyBow();
    f.Npc().AddItem(kDagger, 1);
    REQUIRE(listener.ServerNpcSwapWeapon(kCombatNpc));
    f.Npc().RemoveItem(kShotSteelArrow, 20, nullptr);
    REQUIRE(ActionListener::GetServerNpcSpareShotRange(f.Npc()) == 0.f);
    REQUIRE_FALSE(listener.ServerNpcSwapWeapon(kCombatNpc));
    REQUIRE(holds(kDagger));
  }
}

// Thornswood #10552. Until 28 Dec 2026 a server NPC had one blow, its plain
// swing: it never made a power attack, never bashed and never raised a shield.
TEST_CASE("A server NPC makes the power attacks and bashes of its own race",
          "[ServerNpcCombat][ServerNpcMoves][PartOne][espm]")
{
  using Blow = ActionListener::ServerNpcBlow;
  CombatFixture f;
  auto& listener = f.p.GetActionListener();
  const auto strike = [&](Blow blow) {
    f.p.Messages().clear();
    const bool struck =
      listener.ServerNpcAttack(kCombatNpc, kCombatHuman, blow);
    if (struck) f.Clock().Advance(std::chrono::milliseconds(600));
    return struck;
  };
  SECTION("A Nord strikes a standing power attack, told as one to the damage")
  {
    GiveRace(f.Npc(), 0x13746);
    TimeAttacksOf(f.Npc());
    REQUIRE(listener.GetServerNpcMoves(f.Npc()).power);
    REQUIRE(listener.GetServerNpcMoves(f.Npc()).bash);
    REQUIRE(strike(Blow::Power));
    REQUIRE(SentSwing(f) == "attackPowerStartInPlace");
    REQUIRE(f.damage->calls == 1);
    REQUIRE(f.damage->last.isPowerAttack);
    REQUIRE_FALSE(f.damage->last.isBashAttack);
  }
  SECTION("and bashes")
  {
    GiveRace(f.Npc(), 0x13746);
    TimeAttacksOf(f.Npc());
    REQUIRE(strike(Blow::Bash));
    REQUIRE(SentSwing(f) == "bashStart");
    REQUIRE(f.damage->calls == 1);
    REQUIRE(f.damage->last.isBashAttack);
    REQUIRE_FALSE(f.damage->last.isPowerAttack);
  }
  SECTION("A draugr's power attack is one of the draugr's")
  {
    GiveRace(f.Npc(), 0xd53);
    TimeAttacksOf(f.Npc());
    std::set<std::string> powers;
    for (const auto& attack :
         ActorCombatValues::RaceAttacks(f.p.worldState, 0xd53)) {
      if (attack.flags & espm::RACE::Data::kAttackPower) {
        powers.insert(attack.event);
      }
    }
    REQUIRE(listener.GetServerNpcMoves(f.Npc()).power);
    REQUIRE(strike(Blow::Power));
    REQUIRE(powers.count(SentSwing(f)));
  }
  SECTION("A troll never strikes the power attack it makes going backwards")
  {
    f.Human().SetPos({ 0, 10, 0 });
    GiveRace(f.Npc(), 0x13205); // TrollRace
    f.Npc().SetEquipment(Equipment());
    TimeAttacksOf(f.Npc());
    std::set<std::string> struck;
    for (int i = 0; i < 6; ++i) {
      REQUIRE(strike(Blow::Power));
      f.Clock().Advance(std::chrono::seconds(5));
      f.Human().SetPercentages({ 1, 1, 1 });
      struck.insert(SentSwing(f));
      f.SwingOver();
    }
    REQUIRE(struck.size() > 1);
    REQUIRE_FALSE(struck.count("attackStartBackwardPower"));
  }
  SECTION("A race with none has none, and does not swing instead")
  {
    f.Human().SetPos({ 0, 10, 0 });
    GiveRace(f.Npc(), 0x13201); // SkeeverRace
    f.Npc().SetEquipment(Equipment());
    TimeAttacksOf(f.Npc());
    REQUIRE_FALSE(listener.GetServerNpcMoves(f.Npc()).bash);
    REQUIRE_FALSE(strike(Blow::Bash));
    REQUIRE(f.damage->calls == 0);
    REQUIRE(SentSwing(f).empty());
  }
}

TEST_CASE("A server NPC raises its shield, and lowers it to strike",
          "[ServerNpcCombat][ServerNpcMoves][PartOne][espm]")
{
  constexpr uint32_t kIronShield = 0x12eb6;
  CombatFixture f;
  const auto holdShield = [&] {
    f.Npc().AddItem(kIronShield, 1);
    auto worn = DaggerEquipment();
    Inventory::ExtraData extra;
    extra.worn_ = true;
    worn.inv.entries.emplace_back(kIronShield, 1, extra);
    f.Npc().SetEquipment(worn);
  };
  SECTION("without one it raises nothing")
  {
    REQUIRE_FALSE(f.p.GetActionListener().GetServerNpcMoves(f.Npc()).shield);
    REQUIRE_FALSE(f.Npc().SetServerBlocking(true));
    REQUIRE_FALSE(f.Npc().IsBlockActive());
    return;
  }
  holdShield();
  REQUIRE(f.p.GetActionListener().GetServerNpcMoves(f.Npc()).shield);
  f.p.Messages().clear();
  REQUIRE(f.Npc().SetServerBlocking(true));
  REQUIRE(f.Npc().IsBlockActive());
  REQUIRE(f.Npc().GetServerMovementMessage().data.isBlocking);
  if (f.p.IsConnected(0)) {
    bool shown = false;
    for (const auto& sent : f.p.Messages()) {
      auto move = dynamic_cast<UpdateMovementMessage*>(sent.message.get());
      shown |= sent.userId == 0 && sent.reliable && move &&
        move->idx == f.Npc().GetIdx() && move->data.isBlocking;
    }
    REQUIRE(shown);
  }
  SECTION("a swing lowers it, and it stays down until the swing is over")
  {
    REQUIRE(f.p.GetActionListener().ServerNpcAttack(kCombatNpc, kCombatHuman));
    REQUIRE_FALSE(f.Npc().IsBlockActive());
    REQUIRE_FALSE(f.Npc().GetServerMovementMessage().data.isBlocking);
    f.Clock().Advance(std::chrono::milliseconds(600));
    REQUIRE_FALSE(f.Npc().SetServerBlocking(true));
    f.SwingOver();
    REQUIRE(f.Npc().SetServerBlocking(true));
  }
  SECTION("a bash comes from behind it")
  {
    REQUIRE(f.p.GetActionListener().ServerNpcAttack(
      kCombatNpc, kCombatHuman, ActionListener::ServerNpcBlow::Bash));
    REQUIRE(f.Npc().IsBlockActive());
  }
  SECTION("a stagger lowers it")
  {
    REQUIRE(f.Npc().StaggerServerNpc());
    REQUIRE_FALSE(f.Npc().IsBlockActive());
    REQUIRE_FALSE(f.Npc().SetServerBlocking(true));
  }
  SECTION("so does death")
  {
    f.Npc().SetIsDead(true);
    REQUIRE_FALSE(f.Npc().IsBlockActive());
    REQUIRE_THROWS_AS(f.Npc().SetServerBlocking(true), std::invalid_argument);
  }
  SECTION("so does putting the weapon away")
  {
    f.Npc().SheatheServerWeapon();
    REQUIRE_FALSE(f.Npc().IsBlockActive());
    REQUIRE_FALSE(f.Npc().GetServerMovementMessage().data.isBlocking);
  }
  SECTION("and a person is nobody's to block with")
  {
    REQUIRE_THROWS_AS(f.Human().SetServerBlocking(true),
                      std::invalid_argument);
  }
}

TEST_CASE("A server NPC steps back facing the one it fights",
          "[ServerNpcCombat][ServerNpcMoves][NpcMovement][PartOne][espm]")
{
  CombatFixture f;
  const auto walk = f.Npc().GetServerMovementSpeeds().walk;
  f.Npc().UpdateServerMovement({ 0, -5, 0 }, { 0, 0, 0 }, walk, 180.f);
  auto message = f.Npc().GetServerMovementMessage();
  REQUIRE(message.data.direction == 180.f);
  REQUIRE(message.data.rot[2] == 0.f);
  f.Npc().UpdateServerMovement({ 0, 0, 0 }, { 0, 0, 0 }, walk);
  REQUIRE(f.Npc().GetServerMovementMessage().data.direction == 0.f);
  f.Npc().UpdateServerMovement({ 0, 0, 0 }, { 0, 0, 0 }, 0, 180.f);
  REQUIRE(f.Npc().GetServerMovementMessage().data.direction == 0.f);
  REQUIRE_THROWS_AS(
    f.Npc().UpdateServerMovement({ 0, 0, 0 }, {}, walk,
                                 std::numeric_limits<float>::quiet_NaN()),
    std::invalid_argument);
}

TEST_CASE("A server NPC's swing says when its first blow lands and when it is over",
          "[ServerNpcCombat][ServerNpcMoves][PartOne][espm]")
{
  using std::chrono::milliseconds;
  CombatFixture f;
  const auto left = [&](std::chrono::system_clock::time_point at) {
    return std::chrono::duration_cast<milliseconds>(
             at - f.p.worldState.GetTimerNow())
      .count();
  };
  f.Clock();
  REQUIRE(f.p.GetActionListener().ServerNpcAttack(kCombatNpc, kCombatHuman));
  REQUIRE(left(f.Npc().GetServerSwingFirstHit()) == 500);
  REQUIRE(left(f.Npc().GetServerSwingEnd()) == 1000);
  // A stagger ends it.
  REQUIRE(f.Npc().StaggerServerNpc());
  REQUIRE(f.Npc().GetServerSwingEnd() < f.p.worldState.GetTimerNow());
  REQUIRE(f.Npc().GetServerSwingFirstHit() < f.p.worldState.GetTimerNow());
}

TEST_CASE("A server NPC remembers how long ago it was hurt",
          "[ServerNpcCombat][ServerNpcMoves][PartOne][espm]")
{
  CombatFixture f;
  REQUIRE(f.Npc().GetServerCombatTargetAge().count() == 0);
  f.Npc().RecordServerCombatTarget(kCombatHuman);
  const auto age = f.Npc().GetServerCombatTargetAge().count();
  REQUIRE(age >= 0);
  REQUIRE(age < 5000);
}
