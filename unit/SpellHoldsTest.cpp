#include "SpellHolds.h"
#include "ActionListener.h"
#include "ActivateMessage.h"
#include "AttackTimingsForTests.h"
#include "CreateActorMessage.h"
#include "HitMessage.h"
#include "OnEquipMessage.h"
#include "SpellCastMessage.h"
#include "TestUtils.hpp"
#include "UpdateAnimationMessage.h"
#include "UpdatePropertyMessage.h"
#include "formulas/TES5DamageFormula.h"
#include "gamemode_events/SpellHoldEvent.h"
#include <algorithm>
#include <catch2/catch_all.hpp>
#include <chrono>
#include <cmath>
#include <fmt/format.h>
#include <memory>
#include <optional>
#include <string>
#include <vector>

// Thornswood #10534. Calm, Fear, Fury, Turn Undead, Courage and Paralyze do
// what they say on the server, which moves the enemies and works out every
// blow. Until this it asked whether they may land, and did nothing.

espm::Loader& GetEspmLoader();

namespace {
using namespace std::chrono_literals;
using HoldKind = SpellHolds::Kind;

constexpr uint32_t kHoldCaster = 0xff000B00;
constexpr uint32_t kHoldPerson = 0xff000B01;
constexpr uint32_t kHoldWolf = 0xff000B02;
constexpr uint32_t kHoldDraugr = 0xff000B03;
constexpr uint32_t kHoldWolfBase = 0x23abe;   // EncWolf, level 2
constexpr uint32_t kHoldDraugrBase = 0x5593c; // EncDraugr01, level 1

constexpr uint32_t kHoldCalm = 0x4dee9;       // level 9, 30 s
constexpr uint32_t kHoldFear = 0x4deea;       // level 9, 30 s
constexpr uint32_t kHoldFury = 0x4deeb;       // level 6, 30 s
constexpr uint32_t kHoldCourage = 0x4dee8;    // 60 s
constexpr uint32_t kHoldParalyze = 0x5ad5f;   // 10 s
constexpr uint32_t kHoldTurnUndead = 0x5dd5d; // level 13, 30 s
constexpr uint32_t kHoldHarmony = 0x7e8db;    // 250 feet, 60 s
constexpr uint32_t kHoldFirebolt = 0x12fd0;
constexpr uint32_t kHoldFlames = 0x12fcd;
constexpr uint32_t kHoldFist = 0x1f4;

class HoldListener : public FakeListener
{
public:
  bool OnMpApiEvent(const GameModeEvent& event) override
  {
    if (std::string(event.GetName()) == "onSpellHold") {
      heard.push_back(event.GetArgumentsJsonArray());
      if (answer) {
        const_cast<SpellHoldEvent&>(static_cast<const SpellHoldEvent&>(event))
          .SetSeconds(*answer);
      }
    }
    return true;
  }

  std::vector<std::string> heard;
  std::optional<float> answer;
};

struct HoldsWorld
{
  PartOne p;
  std::shared_ptr<HoldListener> listener = std::make_shared<HoldListener>();
  std::optional<TestTimerClock> clock;

  HoldsWorld()
  {
    p.AttachEspm(&GetEspmLoader());
    p.AddListener(listener);
    p.SetDamageFormula(
      std::make_unique<TES5DamageFormula>(DamageFormulaWithoutCriticals()));
    DoConnect(p, 0);
    DoConnect(p, 1);
    p.CreateActor(kHoldCaster, { 0, 0, 0 }, 0, 0x3c);
    p.CreateActor(kHoldPerson, { 0, 60, 0 }, 0, 0x3c);
    p.SetUserActor(0, kHoldCaster);
    p.SetUserActor(1, kHoldPerson);
    AddNpc(kHoldWolf, kHoldWolfBase, { 0, 40, 0 });
    for (const auto id : { kHoldCaster, kHoldPerson, kHoldWolf }) {
      At(id).ForceSubscriptionsUpdate();
    }
    clock.emplace(p.worldState);
    TimeAttacksOf(Wolf());
    Wolf().DrawServerWeapon(std::chrono::steady_clock::now() - 10s);
    p.Messages().clear();
  }

  void AddNpc(uint32_t id, uint32_t base, NiPoint3 pos)
  {
    p.worldState.AddForm(
      std::make_unique<MpActor>(LocationalData{ pos, {}, FormDesc::Tamriel() },
                                p.CreateFormCallbacks(), base),
      id);
    At(id).SetServerControlled(true);
    At(id).ForceSubscriptionsUpdate();
  }

  MpActor& At(uint32_t id) { return p.worldState.GetFormAt<MpActor>(id); }
  MpActor& Caster() { return At(kHoldCaster); }
  MpActor& Person() { return At(kHoldPerson); }
  MpActor& Wolf() { return At(kHoldWolf); }

  void Hold(uint32_t id, uint32_t spell)
  {
    At(id).AddSpell(spell);
    Equipment equipment;
    equipment.rightSpell = spell;
    At(id).SetEquipment(equipment);
  }
  void Cast(uint32_t spell, uint32_t user = 0)
  {
    RawMessageData raw{};
    raw.userId = user;
    SpellCastMessage cast;
    cast.data.caster = 0x14;
    cast.data.spell = spell;
    cast.data.castingSource = 1;
    p.GetActionListener().OnSpellCast(raw, cast);
  }
  void Hit(uint32_t source, uint32_t target, uint32_t user = 0)
  {
    RawMessageData raw{};
    raw.userId = user;
    HitMessage hit;
    hit.data.aggressor = 0x14;
    hit.data.target = target;
    hit.data.source = source;
    p.GetActionListener().OnHit(raw, hit);
  }
  void CastAt(uint32_t spell, uint32_t target)
  {
    Hold(kHoldCaster, spell);
    Cast(spell);
    Hit(spell, target);
  }
  std::string MoodOf(uint32_t id)
  {
    const auto mood = At(id).GetMood();
    return mood ? SpellHolds::NameOf(mood->kind) : "";
  }
  // What this person's game was told of who is frozen, in order.
  std::vector<std::string> Told(uint32_t user, uint32_t id)
  {
    std::vector<std::string> told;
    for (const auto& sent : p.Messages()) {
      const auto* said =
        dynamic_cast<UpdatePropertyMessage*>(sent.message.get());
      if (said && sent.userId == user && said->propName == "isFrozen" &&
          said->idx == At(id).GetIdx()) {
        told.push_back(said->dataDump);
      }
    }
    return told;
  }
};
}

TEST_CASE("A calmed enemy stops fighting until somebody strikes it",
          "[SpellHolds][espm]")
{
  HoldsWorld w;
  w.Wolf().RecordServerCombatTarget(kHoldCaster);
  REQUIRE(w.Wolf().GetServerCombatTarget() == kHoldCaster);

  w.CastAt(kHoldCalm, kHoldWolf);
  REQUIRE(w.MoodOf(kHoldWolf) == "calm");
  REQUIRE(w.Wolf().GetMood()->causerId == kHoldCaster);
  REQUIRE(w.Wolf().GetServerCombatTarget() == 0);

  SECTION("For as long as the spell says")
  {
    w.clock->Advance(29s);
    REQUIRE(w.MoodOf(kHoldWolf) == "calm");
    w.clock->Advance(1001ms);
    REQUIRE(w.MoodOf(kHoldWolf).empty());
  }
  SECTION("A blow ends it")
  {
    w.Hit(kHoldFist, kHoldWolf);
    REQUIRE(w.MoodOf(kHoldWolf).empty());
    REQUIRE(w.Wolf().GetServerCombatTarget() == kHoldCaster);
  }
  SECTION("Death ends it")
  {
    w.Wolf().SetIsDead(true);
    REQUIRE(w.MoodOf(kHoldWolf).empty());
  }
}

TEST_CASE("One mood takes another's place, and courage keeps fear away",
          "[SpellHolds][espm]")
{
  HoldsWorld w;
  w.CastAt(kHoldFear, kHoldWolf);
  REQUIRE(w.MoodOf(kHoldWolf) == "fear");

  SECTION("Fury")
  {
    w.CastAt(kHoldFury, kHoldWolf);
    REQUIRE(w.MoodOf(kHoldWolf) == "frenzy");
    // The first one's time does not end the second.
    w.clock->Advance(5s);
    w.CastAt(kHoldFear, kHoldWolf);
    REQUIRE(w.MoodOf(kHoldWolf) == "fear");
    w.clock->Advance(26s);
    REQUIRE(w.MoodOf(kHoldWolf) == "fear");
  }
  SECTION("Courage")
  {
    w.CastAt(kHoldCourage, kHoldWolf);
    REQUIRE(w.MoodOf(kHoldWolf).empty());
    REQUIRE(w.Wolf().GetSpellHold(HoldKind::Rally));
    w.CastAt(kHoldFear, kHoldWolf);
    REQUIRE(w.MoodOf(kHoldWolf).empty());
    w.clock->Advance(61s);
    REQUIRE_FALSE(w.Wolf().GetSpellHold(HoldKind::Rally));
  }
}

TEST_CASE("Turn Undead frightens the undead and nobody else",
          "[SpellHolds][espm]")
{
  HoldsWorld w;
  w.AddNpc(kHoldDraugr, kHoldDraugrBase, { 40, 40, 0 });
  w.CastAt(kHoldTurnUndead, kHoldDraugr);
  REQUIRE(w.MoodOf(kHoldDraugr) == "fear");
  w.CastAt(kHoldTurnUndead, kHoldWolf);
  REQUIRE(w.MoodOf(kHoldWolf).empty());
}

TEST_CASE("Harmony calms everybody around, those in a fight with its caster "
          "too",
          "[SpellHolds][espm]")
{
  HoldsWorld w;
  w.Wolf().RecordServerCombatTarget(kHoldCaster);
  w.Hold(kHoldCaster, kHoldHarmony);
  w.Cast(kHoldHarmony);
  REQUIRE(w.MoodOf(kHoldWolf) == "calm");
  REQUIRE(w.MoodOf(kHoldPerson) == "calm");
  REQUIRE(w.MoodOf(kHoldCaster).empty());
}

TEST_CASE("A frozen enemy neither moves nor strikes, and every game near it "
          "is told",
          "[SpellHolds][espm]")
{
  HoldsWorld w;
  auto& listener = w.p.GetActionListener();
  // Its bite is on the way as the spell lands.
  REQUIRE(listener.ServerNpcAttack(kHoldWolf, kHoldPerson));
  w.p.Messages().clear();
  w.CastAt(kHoldParalyze, kHoldWolf);
  REQUIRE(w.Wolf().IsFrozen());
  REQUIRE(w.Told(0, kHoldWolf) == std::vector<std::string>{ "true" });
  REQUIRE(w.Told(1, kHoldWolf) == std::vector<std::string>{ "true" });
  REQUIRE(w.Wolf().GetLastAnimEvent()->animEventName == "attackStop");

  w.clock->Advance(2s);
  REQUIRE(w.Person().GetActorValues().healthPercentage == 1.f);
  REQUIRE_FALSE(listener.ServerNpcAttack(kHoldWolf, kHoldPerson));
  const auto pos = w.Wolf().GetPos();
  w.Wolf().UpdateServerMovement({ pos.x + 5, pos.y, pos.z },
                                w.Wolf().GetAngle(), 1);
  REQUIRE(w.Wolf().GetPos() == pos);

  // Somebody who comes near now sees it frozen.
  CreateActorMessage created;
  w.Wolf().VisitProperties(created, VisitPropertiesMode::OnlyPublic);
  REQUIRE(std::any_of(
    created.customPropsJsonDumps.begin(), created.customPropsJsonDumps.end(),
    [](const auto& prop) {
      return prop.propName == "isFrozen" && prop.propValueJsonDump == "true";
    }));

  w.p.Messages().clear();
  w.clock->Advance(8001ms);
  REQUIRE_FALSE(w.Wolf().IsFrozen());
  REQUIRE(w.Told(1, kHoldWolf) == std::vector<std::string>{ "false" });
  REQUIRE(listener.ServerNpcAttack(kHoldWolf, kHoldPerson));
}

TEST_CASE("An enemy frozen, calmed or frightened lowers its shield",
          "[SpellHolds][espm]")
{
  constexpr uint32_t kShield = 0x12eb6; // iron
  HoldsWorld w;
  w.AddNpc(kHoldDraugr, kHoldDraugrBase, { 0, 80, 0 });
  auto& draugr = w.At(kHoldDraugr);
  draugr.AddItem(kShield, 1);
  Equipment worn = draugr.GetEquipment();
  Inventory::ExtraData extra;
  extra.worn_ = true;
  worn.inv.entries.emplace_back(kShield, 1, extra);
  draugr.SetEquipment(worn);
  draugr.DrawServerWeapon(std::chrono::steady_clock::now() - 10s);

  for (const auto kind : { HoldKind::Frozen, HoldKind::Calm, HoldKind::Fear }) {
    REQUIRE(draugr.SetServerBlocking(true));
    draugr.HoldBySpell(kind, kHoldCaster, 3s);
    REQUIRE_FALSE(draugr.IsBlockActive());
    if (kind == HoldKind::Frozen) {
      REQUIRE_FALSE(draugr.SetServerBlocking(true));
    }
    w.clock->Advance(3s);
  }
}

TEST_CASE("A frozen person strikes nobody and casts nothing",
          "[SpellHolds][espm]")
{
  HoldsWorld w;
  w.Hold(kHoldPerson, kHoldFlames);
  w.CastAt(kHoldParalyze, kHoldPerson);
  REQUIRE(w.Person().IsFrozen());
  REQUIRE(w.Told(1, kHoldPerson) == std::vector<std::string>{ "true" });

  w.Hit(kHoldFist, kHoldCaster, 1);
  w.Hit(kHoldFlames, kHoldCaster, 1);
  REQUIRE(w.Caster().GetActorValues().healthPercentage == 1.f);
  w.p.Messages().clear();
  w.Cast(kHoldFlames, 1);
  REQUIRE(std::none_of(
    w.p.Messages().begin(), w.p.Messages().end(), [](const auto& sent) {
      return dynamic_cast<SpellCastMessage*>(sent.message.get()) != nullptr;
    }));

  w.clock->Advance(10001ms);
  REQUIRE_FALSE(w.Person().IsFrozen());
  w.Hit(kHoldFist, kHoldCaster, 1);
  REQUIRE(w.Caster().GetActorValues().healthPercentage < 1.f);
}

TEST_CASE("The gamemode says how long a spell holds", "[SpellHolds][espm]")
{
  HoldsWorld w;
  SECTION("It hears who, by whom, what, how long and with what")
  {
    w.CastAt(kHoldParalyze, kHoldPerson);
    REQUIRE(w.listener->heard ==
            std::vector<std::string>{ fmt::format("[{},{},\"frozen\",10,{}]",
                                                  kHoldPerson, kHoldCaster,
                                                  kHoldParalyze) });
  }
  SECTION("Three seconds")
  {
    w.listener->answer = 3.f;
    w.CastAt(kHoldParalyze, kHoldPerson);
    w.clock->Advance(2900ms);
    REQUIRE(w.Person().IsFrozen());
    w.clock->Advance(101ms);
    REQUIRE_FALSE(w.Person().IsFrozen());
  }
  SECTION("Not at all: whoever it was cast at fights back")
  {
    w.listener->answer = 0.f;
    w.CastAt(kHoldFear, kHoldWolf);
    REQUIRE(w.listener->heard.size() == 1);
    REQUIRE(w.MoodOf(kHoldWolf).empty());
    REQUIRE(w.Wolf().GetServerCombatTarget() == kHoldCaster);
  }
  SECTION("A time that is no time changes nothing")
  {
    SpellHoldEvent event(kHoldWolf, kHoldCaster, HoldKind::Calm, 5.f, 1);
    REQUIRE_FALSE(event.SetSeconds(-1.f));
    REQUIRE_FALSE(event.SetSeconds(std::nanf("")));
    REQUIRE(event.GetSeconds() == 5.f);
    REQUIRE(event.SetSeconds(0.f));
  }
}

// Thornswood #10550. Who is invisible is the server's to say, so everybody
// near sees the same and an enemy can be told.
namespace {
constexpr uint32_t kHoldInvisibility = 0x27eb6; // 30 s
constexpr uint32_t kHoldInvisiblePotion = 0x3eb3e;

struct InvisibleWorld : HoldsWorld
{
  InvisibleWorld()
  {
    // Nobody near is told of a person with no face.
    Appearance face;
    Caster().SetAppearance(&face);
    p.Messages().clear();
    Hold(kHoldCaster, kHoldInvisibility);
    Cast(kHoldInvisibility);
  }
  void Animate(const char* name)
  {
    RawMessageData raw{};
    raw.userId = 0;
    UpdateAnimationMessage msg;
    msg.idx = Caster().GetIdx();
    msg.data.numChanges = ++changes;
    msg.data.animEventName = name;
    // The bytes it goes on to whoever is near as.
    static uint8_t relayed[] = { Networking::MinPacketId, '{', '}' };
    raw.unparsed = relayed;
    raw.unparsedLength = std::size(relayed);
    p.GetActionListener().OnUpdateAnimation(raw, msg);
  }
  std::vector<std::string> ToldUnseen(uint32_t user)
  {
    std::vector<std::string> told;
    for (const auto& sent : p.Messages()) {
      const auto* said =
        dynamic_cast<UpdatePropertyMessage*>(sent.message.get());
      if (said && sent.userId == user && said->propName == "isInvisible" &&
          said->idx == Caster().GetIdx()) {
        told.push_back(said->dataDump);
      }
    }
    return told;
  }
  uint32_t changes = 0;
};
}

TEST_CASE("Invisibility hides its caster for its time, and everybody near is "
          "told",
          "[SpellHolds][espm]")
{
  InvisibleWorld w;
  REQUIRE(w.Caster().IsInvisible());
  REQUIRE(w.listener->heard.size() == 1);
  REQUIRE(w.listener->heard[0].find("invisible") != std::string::npos);
  for (const uint32_t user : { 0, 1 }) {
    CAPTURE(user);
    REQUIRE(w.ToldUnseen(user) == std::vector<std::string>{ "true" });
  }
  // It is no mood: they may still be calmed.
  REQUIRE(w.MoodOf(kHoldCaster).empty());

  CreateActorMessage created;
  w.Caster().VisitProperties(created, VisitPropertiesMode::OnlyPublic);
  REQUIRE(std::any_of(created.customPropsJsonDumps.begin(),
                      created.customPropsJsonDumps.end(),
                      [](const auto& prop) {
                        return prop.propName == "isInvisible" &&
                          prop.propValueJsonDump == "true";
                      }));

  w.clock->Advance(29s);
  REQUIRE(w.Caster().IsInvisible());
  w.p.Messages().clear();
  w.clock->Advance(1001ms);
  REQUIRE_FALSE(w.Caster().IsInvisible());
  REQUIRE(w.ToldUnseen(1) == std::vector<std::string>{ "false" });
}

TEST_CASE("Striking, shooting, casting, touching something and dying end "
          "being invisible",
          "[SpellHolds][espm]")
{
  InvisibleWorld w;
  REQUIRE(w.Caster().IsInvisible());

  SECTION("A step or a drawn weapon does not")
  {
    w.Animate("moveStart");
    w.Animate("Skyrim_WeapEquip");
    REQUIRE(w.Caster().IsInvisible());
  }
  SECTION("Each attack")
  {
    const char* attack =
      GENERATE("attackStart", "attackPowerStartInPlace", "bashStart",
               "bowAttackStart", "crossbowAttackStart");
    CAPTURE(attack);
    w.Animate(attack);
    REQUIRE_FALSE(w.Caster().IsInvisible());
  }
  SECTION("A cast")
  {
    w.Hold(kHoldCaster, kHoldFirebolt);
    w.Cast(kHoldFirebolt);
    REQUIRE_FALSE(w.Caster().IsInvisible());
  }
  SECTION("The same spell again begins its time anew")
  {
    w.clock->Advance(20s);
    w.Cast(kHoldInvisibility);
    w.clock->Advance(20s);
    REQUIRE(w.Caster().IsInvisible());
  }
  SECTION("Touching something")
  {
    w.p.worldState.AddForm(
      std::make_unique<MpObjectReference>(
        LocationalData{ { 10, 0, 0 }, {}, FormDesc::Tamriel() },
        w.p.CreateFormCallbacks(), 0x1ef04, "CONT"),
      0xff000B10);
    w.At(kHoldCaster).ForceSubscriptionsUpdate();
    RawMessageData raw{};
    raw.userId = 0;
    ActivateMessage touch;
    touch.data.caster = 0x14;
    touch.data.target = 0xff000B10;
    touch.data.isSecondActivation = false;
    w.p.GetActionListener().OnActivate(raw, touch);
    REQUIRE_FALSE(w.Caster().IsInvisible());
  }
  SECTION("Dying")
  {
    w.Caster().Kill();
    REQUIRE_FALSE(w.Caster().IsInvisible());
  }
}

TEST_CASE("An invisibility potion hides whoever drinks it",
          "[SpellHolds][espm]")
{
  HoldsWorld w;
  w.Caster().AddItem(kHoldInvisiblePotion, 1);
  REQUIRE_FALSE(w.Caster().IsInvisible());
  RawMessageData raw{};
  raw.userId = 0;
  OnEquipMessage drink;
  drink.baseId = kHoldInvisiblePotion;
  w.p.GetActionListener().OnEquip(raw, drink);
  REQUIRE(w.Caster().IsInvisible());
}

TEST_CASE("An invisible enemy is seen as it strikes", "[SpellHolds][espm]")
{
  HoldsWorld w;
  w.Wolf().HoldBySpell(HoldKind::Invisible, kHoldWolf, 30s);
  REQUIRE(w.Wolf().IsInvisible());
  REQUIRE(w.p.GetActionListener().ServerNpcAttack(kHoldWolf, kHoldPerson));
  REQUIRE_FALSE(w.Wolf().IsInvisible());
}

TEST_CASE("Every hold has a name of its own", "[SpellHolds]")
{
  for (size_t i = 0; i < SpellHolds::kKinds; ++i) {
    const auto kind = static_cast<HoldKind>(i);
    REQUIRE(SpellHolds::KindNamed(SpellHolds::NameOf(kind)) == kind);
  }
  REQUIRE_FALSE(SpellHolds::KindNamed("").has_value());
}
