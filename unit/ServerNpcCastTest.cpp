#include "ActionListener.h"
#include "AttackTimingsForTests.h"
#include "HitMessage.h"
#include "ServerNpcSpells.h"
#include "SpellCastMessage.h"
#include "SpellWards.h"
#include "TestUtils.hpp"
#include "UpdateAnimationMessage.h"
#include "formulas/TES5DamageFormula.h"
#include "libespm/espm.h"
#include <algorithm>
#include <chrono>
#include <memory>
#include <optional>
#include <string>
#include <vector>

// Thornswood #10536. A server NPC casts its own spells
// (ActionListener::ServerNpcCast, ServerNpcSpells).

espm::Loader& GetEspmLoader();

namespace {
using namespace std::chrono_literals;
using CastKind = ServerNpcSpells::Kind;

constexpr uint32_t kCastMage = 0xff000E00;
constexpr uint32_t kCastPerson = 0xff000E01;
constexpr uint32_t kCastOther = 0xff000E02;

// EncWarlock02TemplateNecro: Frostbite and Ice Spike in the right hand, a
// Lesser Ward, Oakflesh, Fast Healing and Raise Zombie in the left.
constexpr uint32_t kCastNecromancer = 0x548ff;
constexpr uint32_t kCastFrostbite = 0xc969d;
constexpr uint32_t kCastIceSpike = 0xc969c;
constexpr uint32_t kCastWard = 0x72319;
constexpr uint32_t kCastRaise = 0xc969e;
constexpr uint32_t kCastOakflesh = 0x72315;
constexpr uint32_t kCastFastHealing = 0x7231c;
// EncAtronachFlameHoldPosLinked256, whose record has a Firebolt of its own.
constexpr uint32_t kCastAtronach = 0xf8b11;
constexpr uint32_t kCastAtronachBolt = 0x7e882;
constexpr uint32_t kCastDraugr = 0x23abe;
constexpr uint32_t kCastDagger = 0x1397e;
constexpr uint32_t kCastFireboltStaff = 0x4c6ca;

struct CastWorld
{
  PartOne p;
  std::optional<TestTimerClock> clock;

  explicit CastWorld(uint32_t mageBase = kCastNecromancer)
  {
    p.AttachEspm(&GetEspmLoader());
    p.SetDamageFormula(
      std::make_unique<TES5DamageFormula>(DamageFormulaWithoutCriticals()));
    p.worldState.npcEnabled = true;
    DoConnect(p, 0);
    p.CreateActor(kCastPerson, { 0, 500, 0 }, 180, 0x3c);
    p.SetUserActor(0, kCastPerson);
    AddNpc(kCastMage, mageBase, { 0, 0, 0 });
    Mage().DrawServerWeapon(std::chrono::steady_clock::now() - 10s);
    clock.emplace(p.worldState);
    p.Messages().clear();
  }

  void AddNpc(uint32_t id, uint32_t base, const NiPoint3& pos)
  {
    p.worldState.AddForm(
      std::make_unique<MpActor>(
        LocationalData{ pos, {}, FormDesc::FromFormId(0x3c, p.worldState.espmFiles) },
        p.CreateFormCallbacks(), base),
      id);
    At(id).SetEquipment(Equipment());
    At(id).SetPercentages({ 1, 1, 1 });
    At(id).SetServerControlled(true);
    At(id).ForceSubscriptionsUpdate();
  }

  MpActor& At(uint32_t id) { return p.worldState.GetFormAt<MpActor>(id); }
  MpActor& Mage() { return At(kCastMage); }
  MpActor& Person() { return At(kCastPerson); }
  float HealthOf(uint32_t id)
  {
    return At(id).GetActorValues().healthPercentage;
  }

  uint32_t Cast(uint32_t spell, uint32_t target, float seconds = 0.f)
  {
    return p.GetActionListener().ServerNpcCast(kCastMage, target, spell,
                                               seconds);
  }
  // The cast itself, once the spell is in its hand.
  uint32_t CastNow(uint32_t spell, uint32_t target, float seconds = 0.f)
  {
    const auto swap = Cast(spell, target, seconds);
    REQUIRE(swap > 0);
    clock->Advance(std::chrono::milliseconds(swap));
    return Cast(spell, target, seconds);
  }
  // The person's own game says the mage's spell hit them.
  void Report(uint32_t spell)
  {
    RawMessageData raw{};
    raw.userId = 0;
    HitMessage hit;
    hit.data.aggressor = kCastMage;
    hit.data.target = 0x14;
    hit.data.source = spell;
    p.GetActionListener().OnHit(raw, hit);
  }

  std::vector<std::string> Events()
  {
    std::vector<std::string> events;
    for (const auto& sent : p.Messages()) {
      const auto* played =
        dynamic_cast<UpdateAnimationMessage*>(sent.message.get());
      if (played && sent.userId == 0 && played->idx == Mage().GetIdx()) {
        events.push_back(played->data.animEventName);
      }
    }
    return events;
  }
  std::vector<SpellCastMsgData> Casts()
  {
    std::vector<SpellCastMsgData> casts;
    for (const auto& sent : p.Messages()) {
      const auto* cast = dynamic_cast<SpellCastMessage*>(sent.message.get());
      if (cast && sent.userId == 0) {
        casts.push_back(cast->data);
      }
    }
    return casts;
  }

  std::optional<ServerNpcSpells::Spell> Find(uint32_t spell)
  {
    const auto all = ServerNpcSpells::Of(Mage());
    const auto it = std::find_if(all.begin(), all.end(), [&](const auto& one) {
      return one.spellId == spell;
    });
    return it == all.end() ? std::nullopt : std::optional(*it);
  }
};

void Hold(MpActor& actor, uint32_t weapon)
{
  actor.AddItem(weapon, 1);
  Equipment equipment = actor.GetEquipment();
  Inventory::ExtraData extra;
  extra.worn_ = true;
  equipment.inv.entries.emplace_back(weapon, 1, extra);
  actor.SetEquipment(equipment);
}
}

TEST_CASE("A server NPC's spells are its record's, each for what it does",
          "[ServerNpcCast][espm]")
{
  SECTION("A necromancer")
  {
    CastWorld w;
    const auto bolt = w.Find(kCastIceSpike);
    REQUIRE(bolt);
    REQUIRE(bolt->kind == CastKind::Bolt);
    REQUIRE(bolt->hand == 1);
    REQUIRE_FALSE(bolt->isHeld);
    REQUIRE(bolt->range > 500.f);
    REQUIRE(bolt->speed > 0.f);

    const auto stream = w.Find(kCastFrostbite);
    REQUIRE(stream);
    REQUIRE(stream->kind == CastKind::Stream);
    REQUIRE(stream->isHeld);

    REQUIRE(w.Find(kCastWard));
    REQUIRE(w.Find(kCastWard)->kind == CastKind::Ward);
    REQUIRE(w.Find(kCastWard)->isHeld);
    REQUIRE(w.Find(kCastWard)->hand == 0);
    REQUIRE(w.Find(kCastOakflesh));
    REQUIRE(w.Find(kCastOakflesh)->kind == CastKind::Armour);
    REQUIRE(w.Find(kCastFastHealing));
    REQUIRE(w.Find(kCastFastHealing)->kind == CastKind::Heal);
    REQUIRE(w.Find(kCastFastHealing)->range == 0.f);
    // The server has nothing for it to do.
    REQUIRE_FALSE(w.Find(kCastRaise));
  }
  SECTION("A flame atronach")
  {
    CastWorld w(kCastAtronach);
    REQUIRE(w.Find(kCastAtronachBolt));
    REQUIRE(w.Find(kCastAtronachBolt)->hand == 0);
    REQUIRE(w.CastNow(kCastAtronachBolt, kCastPerson) > 0);
    REQUIRE(w.Events().back() == "Spell_FireForget_LH");
  }
  SECTION("A draugr that knows none")
  {
    CastWorld w(kCastDraugr);
    REQUIRE(ServerNpcSpells::Of(w.Mage()).empty());
    REQUIRE(w.Cast(kCastIceSpike, kCastPerson) == 0);
  }
  SECTION("A staff in the hand casts its enchantment")
  {
    CastWorld w(kCastDraugr);
    Hold(w.Mage(), kCastFireboltStaff);
    // A draugr has no way to cast with its right hand.
    REQUIRE(ServerNpcSpells::Of(w.Mage()).empty());

    CastWorld mage;
    Hold(mage.Mage(), kCastFireboltStaff);
    const auto spells = ServerNpcSpells::Of(mage.Mage());
    const auto staff =
      std::find_if(spells.begin(), spells.end(),
                   [](const auto& spell) { return spell.isStaff; });
    REQUIRE(staff != spells.end());
    REQUIRE(staff->hand == 1);
    // The hand with the staff casts nothing else.
    REQUIRE_FALSE(mage.Find(kCastIceSpike));
    REQUIRE(mage.Find(kCastWard));
    REQUIRE(mage.Cast(staff->spellId, kCastPerson, 1.f) > 0);
    mage.clock->Advance(5s);
    REQUIRE(mage.Casts().size() == 1);
    REQUIRE(mage.Casts()[0].spell == staff->spellId);
    // Thornswood #10579. As its enchanted sword, its staff does not run out.
    const auto held = mage.Mage().GetEquippedWeapon()[1];
    REQUIRE(held);
    REQUIRE_FALSE(held->chargePercent);
  }
}

TEST_CASE("A server NPC's bolt hurts a person once, when their game says so",
          "[ServerNpcCast][espm]")
{
  CastWorld w;
  Hold(w.Mage(), kCastDagger);
  w.Report(kCastIceSpike);
  REQUIRE(w.HealthOf(kCastPerson) == 1.f);

  // The dagger goes away and the spell comes into that hand first.
  const auto swap = w.Cast(kCastIceSpike, kCastPerson);
  REQUIRE(swap > 0);
  REQUIRE(w.Mage().GetEquipment().rightSpell == kCastIceSpike);
  REQUIRE_FALSE(w.Mage().GetEquippedWeapon()[1]);
  REQUIRE(w.Events().empty());
  w.clock->Advance(std::chrono::milliseconds(swap));

  const auto whole = w.Cast(kCastIceSpike, kCastPerson);
  REQUIRE(whole > 1000);
  REQUIRE(w.Casts().empty());
  // Asked again it is still at the same one.
  REQUIRE(w.Cast(kCastIceSpike, kCastPerson) == whole);
  w.clock->Advance(std::chrono::milliseconds(whole));
  REQUIRE(w.Events() ==
          std::vector<std::string>{ "MRh_SpellAimedStart",
                                    "MRh_SpellReady_Event",
                                    "MRh_SpellRelease_Event" });
  const auto casts = w.Casts();
  REQUIRE(casts.size() == 1);
  REQUIRE(casts[0].caster == kCastMage);
  REQUIRE(casts[0].target == kCastPerson);
  REQUIRE(casts[0].spell == kCastIceSpike);
  REQUIRE(casts[0].castingSource == 1);
  REQUIRE_FALSE(casts[0].interruptCast);
  REQUIRE(casts[0].actorAnimationVariables.booleans.empty());

  // It flies in the person's own game, which says whether it hit.
  REQUIRE(w.HealthOf(kCastPerson) == 1.f);
  w.Report(kCastIceSpike);
  const float after = w.HealthOf(kCastPerson);
  REQUIRE(after < 1.f);
  w.Report(kCastIceSpike);
  REQUIRE(w.HealthOf(kCastPerson) == after);

  // It takes its dagger again before it strikes.
  TimeAttacksOf(w.Mage());
  w.Person().SetPos({ 0, 60, 0 });
  w.p.GetActionListener().ServerNpcAttack(kCastMage, kCastPerson);
  REQUIRE(w.Mage().GetEquipment().rightSpell.value_or(0) == 0);
  REQUIRE(w.Mage().GetEquippedWeapon()[1]);
}

TEST_CASE("The server lands a server NPC's spell on another NPC",
          "[ServerNpcCast][espm]")
{
  CastWorld w;
  w.AddNpc(kCastOther, kCastNecromancer, { 0, 400, 0 });
  SECTION("A bolt, after it has flown there")
  {
    const auto whole = w.CastNow(kCastIceSpike, kCastOther);
    REQUIRE(w.HealthOf(kCastOther) == 1.f);
    w.clock->Advance(std::chrono::milliseconds(whole));
    w.clock->Advance(1s);
    const float after = w.HealthOf(kCastOther);
    REQUIRE(after < 1.f);
    w.clock->Advance(5s);
    REQUIRE(w.HealthOf(kCastOther) == after);
  }
  SECTION("A stream, each second it is held")
  {
    w.At(kCastOther).SetPos({ 0, 100, 0 });
    const auto whole = w.CastNow(kCastFrostbite, kCastOther, 3.f);
    REQUIRE(whole > 3000);
    std::vector<float> healths{ 1.f };
    for (int i = 0; i < 60; ++i) {
      w.clock->Advance(100ms);
      if (w.HealthOf(kCastOther) < healths.back()) {
        healths.push_back(w.HealthOf(kCastOther));
      }
    }
    REQUIRE(healths.size() >= 4);
    const auto casts = w.Casts();
    REQUIRE(casts.size() == 2);
    REQUIRE_FALSE(casts[0].interruptCast);
    REQUIRE(casts[1].interruptCast);
    REQUIRE(w.Events().back() == "MRh_Equipped_Event");
    const float after = w.HealthOf(kCastOther);
    w.clock->Advance(5s);
    REQUIRE(w.HealthOf(kCastOther) == after);
  }
}

TEST_CASE("A stagger, a freeze or its death stops a server NPC's cast",
          "[ServerNpcCast][espm]")
{
  CastWorld w;
  SECTION("As it charges, nothing is cast")
  {
    w.CastNow(kCastIceSpike, kCastPerson);
    w.Mage().HoldBySpell(SpellHolds::Kind::Frozen, kCastPerson, 1s);
    REQUIRE(w.Events().back() == "MRh_Equipped_Event");
    w.clock->Advance(5s);
    REQUIRE(w.Casts().empty());
  }
  SECTION("A stream ends in every game")
  {
    w.Person().SetPos({ 0, 100, 0 });
    w.CastNow(kCastFrostbite, kCastPerson, 10.f);
    w.clock->Advance(1s);
    w.Report(kCastFrostbite);
    REQUIRE(w.HealthOf(kCastPerson) < 1.f);
    SECTION("Staggered") { REQUIRE(w.Mage().StaggerServerNpc()); }
    SECTION("Killed") { w.Mage().Kill(); }
    REQUIRE(w.Casts().size() == 2);
    REQUIRE(w.Casts().back().interruptCast);
    // What had left the hand lands yet, and then no more.
    w.clock->Advance(10s);
    const float after = w.HealthOf(kCastPerson);
    w.Report(kCastFrostbite);
    REQUIRE(w.HealthOf(kCastPerson) == after);
  }
  SECTION("Whom it was for has fallen")
  {
    w.CastNow(kCastIceSpike, kCastPerson);
    w.Person().Kill();
    w.clock->Advance(5s);
    REQUIRE(w.Casts().empty());
    REQUIRE(w.Events().back() == "MRh_Equipped_Event");
  }
}

TEST_CASE("A server NPC heals, wards and hardens itself",
          "[ServerNpcCast][espm]")
{
  CastWorld w;
  // Only on itself, and an aimed one only at somebody else.
  REQUIRE(w.Cast(kCastWard, kCastPerson, 2.f) == 0);
  REQUIRE(w.Cast(kCastIceSpike, kCastMage) == 0);
  // One that is held needs a time, and one it does not know is no cast.
  REQUIRE(w.Cast(kCastWard, kCastMage) == 0);
  REQUIRE(w.Cast(0x12fcd, kCastPerson, 1.f) == 0);

  SECTION("A heal")
  {
    w.Mage().SetPercentages({ 0.3f, 1, 1 });
    w.CastNow(kCastFastHealing, kCastMage);
    w.clock->Advance(3s);
    REQUIRE(w.HealthOf(kCastMage) > 0.3f);
    REQUIRE(w.Events().front() == "MLh_SpellSelfStart");
  }
  SECTION("A ward, for as long as it is held")
  {
    w.CastNow(kCastWard, kCastMage, 2.f);
    REQUIRE(w.Events().front() == "MLh_WardStart");
    w.clock->Advance(1s);
    REQUIRE(SpellWards::PowerOf(w.Mage()) > 0.f);
    w.clock->Advance(5s);
    REQUIRE(SpellWards::PowerOf(w.Mage()) == 0.f);
  }
}
