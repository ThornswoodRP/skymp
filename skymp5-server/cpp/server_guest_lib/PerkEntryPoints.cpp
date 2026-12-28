#include "PerkEntryPoints.h"

#include "ActiveEffects.h"
#include "ActorCombatValues.h"
#include "EvaluateTemplate.h"
#include "MpActor.h"
#include "MpObjectReference.h"
#include "WorldState.h"
#include "libespm/espm.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <nlohmann/json.hpp>
#include <cstring>
#include <limits>
#include <optional>
#include <random>
#include <set>
#include <spdlog/spdlog.h>
#include <string>

namespace {

using espm::ConditionRecord;
using espm::CTDA;

// What a condition, a tab or an entry comes to. kUnknown: the server can't
// tell, and the entry is left out.
enum class Holds
{
  kYes,
  kNo,
  kUnknown
};

struct Value
{
  std::optional<float> value;
  std::string why;
};

// The NPC_ record named Player, which is every person's base.
constexpr uint32_t kPlayerBaseId = 0x7;

// The functions an entry's data can use (PERK DATA's second byte).
enum EntryFunction : uint8_t
{
  kSetValue = 1,
  kAddValue = 2,
  kMultiplyValue = 3,
  kAddRangeToValue = 4,
  kAddActorValueMult = 5,
  kSetToActorValueMult = 12,
  kMultiplyActorValueMult = 13,
  kMultiplyOnePlusActorValueMult = 14,
};

// The condition functions (CTDA's function index) these entry points use.
using enum CTDA::Function;

bool Contains(const std::vector<uint32_t>& ids, uint32_t id)
{
  return std::find(ids.begin(), ids.end(), id) != ids.end();
}

// THORNSWOOD PATCH (Thornswood #9823, Patrick's answer A on 22 Dec 2026:
// daggers count like every one-handed weapon). The two hidden perks every
// person holds, PerkSkillBoosts (OneHandedMod, an enchantment or the skill
// tree) and AlchemySkillBoosts (OneHandedPowerMod, a potion), multiply a
// One-Handed blow only when its weapon has WeapTypeSword, WeapTypeWarAxe or
// WeapTypeMace, ORed on the weapon tab (measured on the Skyrim.esm the unit
// tests load, 22 Dec: entry 11 of each). The record names no dagger, so a
// dagger gained nothing from One-Handed points or potions. Here those two
// perks' weapon tabs take WeapTypeDagger as well, a fourth ORed condition of
// the same shape, the way the Unofficial Skyrim Patch fixed the record.
constexpr uint32_t kPerkSkillBoosts = 0xcf788;
constexpr uint32_t kAlchemySkillBoosts = 0xa725c;
constexpr uint32_t kWeapTypeSword = 0x1e711;
constexpr uint32_t kWeapTypeDagger = 0x1e713;

std::optional<std::vector<ConditionRecord>> WithDagger(
  uint32_t perkId, const espm::LookupResult& perk,
  const std::vector<ConditionRecord>& tab)
{
  if (perkId != kPerkSkillBoosts && perkId != kAlchemySkillBoosts) {
    return std::nullopt;
  }
  const ConditionRecord* sword = nullptr;
  for (const auto& condition : tab) {
    if (condition.ctda.functionIndex != kHasKeyword) {
      continue;
    }
    const uint32_t keyword =
      perk.ToGlobalId(condition.ctda.GetDefaultData().firstParameter);
    if (keyword == kWeapTypeDagger) {
      return std::nullopt; // the record already names it
    }
    if (keyword == kWeapTypeSword) {
      sword = &condition;
    }
  }
  if (!sword) {
    return std::nullopt;
  }
  ConditionRecord dagger = *sword;
  auto data = dagger.ctda.GetDefaultData();
  // The same file as the sword's keyword: Skyrim.esm's.
  data.firstParameter = (data.firstParameter & 0xff000000) | kWeapTypeDagger;
  std::memcpy(dagger.ctda.functionData, &data, sizeof(data));
  dagger.ctda.operatorFlag |= static_cast<uint8_t>(CTDA::Flags::OR);
  std::vector<ConditionRecord> result = tab;
  result.push_back(std::move(dagger));
  return result;
}

// An actor's keywords: its race's and its base record's (through its
// templates, Use Keywords), each in global ids.
// Skyrim.esm's ActorTypeUndead, which the game's IsUndead asks for.
constexpr uint32_t kActorTypeUndead = 0x13796;

std::vector<uint32_t> ActorKeywords(const MpActor& actor)
{
  WorldState* worldState = actor.GetParent();
  auto& browser = worldState->GetEspm().GetBrowser();
  auto& cache = worldState->GetEspmCache();
  std::vector<uint32_t> keywords =
    browser.LookupById(actor.GetRaceId()).GetGlobalKeywordIds(cache);
  const auto own = EvaluateTemplateNoThrow<espm::NPC_::UseKeywords>(
    worldState, actor.GetBaseId(), actor.GetTemplateChain(),
    [&](const auto& npcLookupResult, const auto&) {
      return npcLookupResult.GetGlobalKeywordIds(cache);
    },
    nullptr);
  if (own) {
    keywords.insert(keywords.end(), own->begin(), own->end());
  }
  // Thornswood #10494: somebody who rose is undead while it lasts.
  if (actor.IsRisen()) {
    keywords.push_back(kActorTypeUndead);
  }
  return keywords;
}

bool HoldsPerk(const MpActor& actor, uint32_t perkId)
{
  for (const auto& [id, rank] : PerkEntryPoints::PerksOf(actor)) {
    if (id == perkId) {
      return true;
    }
  }
  return false;
}

bool InFaction(const MpActor& actor, uint32_t factionId)
{
  WorldState* worldState = actor.GetParent();
  // GetChangeForm gives a copy; the factions are read from it.
  const auto changeForm = actor.GetChangeForm();
  const auto& factions = changeForm.factions;
  if (factions.has_value()) {
    for (const auto& faction : *factions) {
      if (faction.formDesc.ToFormId(worldState->espmFiles) == factionId) {
        return true;
      }
    }
    return false;
  }
  const auto fromRecord = EvaluateTemplateNoThrow<espm::NPC_::UseFactions>(
    worldState, actor.GetBaseId(), actor.GetTemplateChain(),
    [&](const auto& npcLookupResult, const auto& npcData) {
      for (const auto& faction : npcData.factions) {
        if (npcLookupResult.ToGlobalId(faction.formId) == factionId) {
          return true;
        }
      }
      return false;
    },
    nullptr);
  return fromRecord.value_or(false);
}

bool WornHasKeyword(const MpActor& actor, uint32_t keywordId)
{
  WorldState* worldState = actor.GetParent();
  auto& browser = worldState->GetEspm().GetBrowser();
  auto& cache = worldState->GetEspmCache();
  for (const auto& entry : actor.GetEquipment().inv.entries) {
    if (entry.GetWorn() == Inventory::Worn::None) {
      continue;
    }
    const auto piece = browser.LookupById(entry.baseId);
    if (!espm::Convert<espm::ARMO>(piece.rec)) {
      continue;
    }
    if (Contains(piece.GetGlobalKeywordIds(cache), keywordId)) {
      return true;
    }
  }
  return false;
}

// Whether the actor is somebody's summoned creature: the gamemode marks each
// one it places for a caster (thornswoodNpcSummon, summons.ts in the
// Thornswood repository). A summon is the only commanded actor a server has.
bool IsSummon(const MpActor& actor)
{
  return nlohmann::json::parse(
           actor.GetDynamicFields().GetValueDump("thornswoodNpcSummon"))
    .is_object();
}

// GetEquippedItemType's answer for a hand (0 left, 1 right), as the game
// numbers it: a weapon's animation type, 9 a spell or scroll, 10 a shield,
// 11 a torch, 12 a crossbow, 0 nothing.
float EquippedItemType(const MpActor& actor, uint32_t hand)
{
  if (hand > 1) {
    return 0.f;
  }
  WorldState* worldState = actor.GetParent();
  const auto weapons = actor.GetEquippedWeapon();
  if (const auto& weapon = weapons[hand]) {
    const auto data = espm::GetData<espm::WEAP>(weapon->baseId, worldState);
    if (data.weapDNAM) {
      return data.weapDNAM->animType == espm::WEAP::AnimType::Crossbow
        ? 12.f
        : static_cast<float>(data.weapDNAM->animType);
    }
  }
  if (actor.GetEquippedScroll()[hand]) {
    return 9.f;
  }
  if (actor.GetEquippedLight()[hand]) {
    return 11.f;
  }
  const auto& equipment = actor.GetEquipment();
  const auto& spell = hand == 0 ? equipment.leftSpell : equipment.rightSpell;
  if (spell && *spell > 0) {
    return 9.f;
  }
  if (actor.GetEquippedShield()[hand]) {
    return 10.f;
  }
  return 0.f;
}

// Thornswood #10588. GetCurrentCastingType and GetCurrentDeliveryType: the
// kind of the spell in a hand (0 left, 1 right) as its record numbers it,
// -1 with none.
Value SpellInHand(const MpActor& actor, uint32_t hand, bool castingType)
{
  const auto& equipment = actor.GetEquipment();
  const auto& spell = hand == 0 ? equipment.leftSpell : equipment.rightSpell;
  WorldState* worldState = actor.GetParent();
  if (hand > 1 || !spell || !*spell) {
    return { -1.f };
  }
  const auto* record = espm::Convert<espm::SPEL>(
    worldState->GetEspm().GetBrowser().LookupById(*spell).rec);
  const auto* item =
    record ? record->GetData(worldState->GetEspmCache()).spellItem : nullptr;
  if (!item) {
    return { -1.f };
  }
  return { castingType ? static_cast<float>(item->castType)
                       : static_cast<float>(item->delivery) };
}

// Thornswood #10588. A disease is a spell of its own type (MpActor cures it
// the same way).
bool HasDisease(const MpActor& actor)
{
  WorldState* worldState = actor.GetParent();
  const auto spells = actor.GetChangeForm().learnedSpells.GetLearnedSpells();
  return std::any_of(spells.begin(), spells.end(), [&](uint32_t spellId) {
    const auto* record = espm::Convert<espm::SPEL>(
      worldState->GetEspm().GetBrowser().LookupById(spellId).rec);
    const auto* item =
      record ? record->GetData(worldState->GetEspmCache()).spellItem : nullptr;
    return item && item->type == espm::SPEL::SpellType::Disease;
  });
}

// 0 to 99.
int RandomPercent()
{
  static std::mt19937 generator{ std::random_device{}() };
  return std::uniform_int_distribution<int>(0, 99)(generator);
}

// Thornswood #10588. Whether other is where the actor looks, inside the 190
// degrees the game lets an NPC see (fDetectionViewCone).
bool Faces(const MpActor& actor, const MpActor& other)
{
  const auto there = other.GetPos() - actor.GetPos();
  const auto view = actor.GetViewDirection();
  const float length = std::hypot(there.x, there.y);
  constexpr float kEdgeCosine = -0.0871557f; // of 95 degrees
  return length < 1.f ||
    (there.x * view.x + there.y * view.y) / length >= kEdgeCosine;
}

// The values the server keeps no running state of, which a condition may
// read through ActorCombatValues: the skills, the skill and school Mods and
// PowerMods, the resistances and the blow's own values. Any other (Health
// itself, an AI variable) is unknown here.
bool IsReadable(espm::ActorValue av)
{
  using espm::ActorValue;
  const auto i = static_cast<int32_t>(av);
  return (i >= static_cast<int32_t>(ActorValue::OneHanded) &&
          i <= static_cast<int32_t>(ActorValue::Enchanting)) ||
    (i >= static_cast<int32_t>(ActorValue::OneHandedMod) &&
     i <= static_cast<int32_t>(ActorValue::EnchantingMod)) ||
    (i >= static_cast<int32_t>(ActorValue::OneHandedPowerMod) &&
     i <= static_cast<int32_t>(ActorValue::EnchantingPowerMod)) ||
    (i >= static_cast<int32_t>(ActorValue::DamageResist) &&
     i <= static_cast<int32_t>(ActorValue::DiseaseResist)) ||
    av == ActorValue::AttackDamageMult || av == ActorValue::UnarmedDamage;
}

// What a condition function answers about an actor tab's subject.
Value Call(const ConditionRecord& condition, const espm::LookupResult& perk,
           const PerkEntryPoints::Subject& subject)
{
  const auto params = condition.ctda.GetDefaultData();
  const uint16_t function = condition.ctda.functionIndex;
  auto formParam = [&] { return perk.ToGlobalId(params.firstParameter); };

  const MpActor* actor = subject.actor;
  switch (function) {
    case kHasKeyword: {
      if (actor) {
        return { Contains(ActorKeywords(*actor), formParam()) ? 1.f : 0.f };
      }
      return { std::nullopt, "HasKeyword on a tab that is not an actor" };
    }
    case kHasPerk:
      if (actor) {
        return { HoldsPerk(*actor, formParam()) ? 1.f : 0.f };
      }
      break;
    case kGetIsID:
      if (actor) {
        const auto baseId = formParam();
        // Thornswood #10534. Every person here has the base Player, and in
        // the game a cast is worked out in that is its own person alone.
        // Harmony asks for it to leave out its caster, not everybody else.
        if (baseId == kPlayerBaseId && subject.caster &&
            subject.caster != actor && subject.caster->IsCreatedAsPlayer()) {
          return { 0.f };
        }
        return { actor->GetBaseId() == baseId ? 1.f : 0.f };
      }
      break;
    case kGetInFaction:
      if (actor) {
        return { InFaction(*actor, formParam()) ? 1.f : 0.f };
      }
      break;
    case kGetLevel:
      if (actor) {
        if (const auto level = PerkEntryPoints::LevelOf(*actor)) {
          return { static_cast<float>(*level) };
        }
        return { std::nullopt, "GetLevel of an NPC whose record is unread" };
      }
      break;
    // Thornswood #9889: what the effects of Odin's Simulacrum spells ask of
    // the actor they land on.
    case kIsActor:
      if (actor) {
        return { 1.f };
      }
      break;
    case kGetDead:
      if (actor) {
        return { actor->IsDead() ? 1.f : 0.f };
      }
      break;
    case kIsEssential:
      if (actor) {
        const auto essential =
          EvaluateTemplateNoThrow<espm::NPC_::UseBaseData>(
            actor->GetParent(), actor->GetBaseId(), actor->GetTemplateChain(),
            [](const auto&, const auto& npcData) {
              return npcData.isEssential;
            },
            nullptr);
        if (essential) {
          return { *essential ? 1.f : 0.f };
        }
        return { std::nullopt,
                 "IsEssential of an NPC whose record is unread" };
      }
      break;
    // Thornswood #10534: what the spells that hold an actor ask of it.
    case kGetRestrained:
      // No script here restrains anybody (Actor.SetRestrained).
      if (actor) {
        return { 0.f };
      }
      break;
    case kGetIsRace:
      if (actor) {
        return { actor->GetRaceId() == formParam() ? 1.f : 0.f };
      }
      break;
    case kIsChild:
      if (actor) {
        const auto race =
          espm::GetData<espm::RACE>(actor->GetRaceId(), actor->GetParent());
        return { race.flags & espm::RACE::Flags::kChild ? 1.f : 0.f };
      }
      break;
    case kIsUndead:
      if (actor) {
        return { Contains(ActorKeywords(*actor), kActorTypeUndead) ? 1.f
                                                                   : 0.f };
      }
      break;
    case kIsCommandedActor:
      if (actor) {
        return { IsSummon(*actor) ? 1.f : 0.f };
      }
      break;
    case kGetShouldAttack:
    case kIsHostileToActor:
      if (actor && subject.caster) {
        return { PerkEntryPoints::IsFighting(*actor, *subject.caster) ? 1.f
                                                                      : 0.f };
      }
      return { std::nullopt,
               "who is hostile to whom, outside a spell that is landing" };
    case kHasMagicEffectKeyword:
      if (actor) {
        const auto keywordId = formParam();
        const bool lands =
          subject.landed && Contains(subject.landed->keywords, keywordId);
        return { lands || ActiveEffects::HasKeyword(*actor, keywordId) ? 1.f
                                                                       : 0.f };
      }
      break;
    // Thornswood #10588: what the effects of the spells that work by a script
    // ask.
    case kHasMagicEffect:
      if (actor) {
        const auto effect = formParam();
        const bool lands =
          subject.landed && Contains(subject.landed->effects, effect);
        return { lands || ActiveEffects::Has(*actor, effect) ? 1.f : 0.f };
      }
      break;
    case kGetCurrentCastingType:
    case kGetCurrentDeliveryType:
      if (actor) {
        return SpellInHand(*actor, params.firstParameter,
                           function == kGetCurrentCastingType);
      }
      break;
    case kGetDisease:
      if (actor) {
        return { HasDisease(*actor) ? 1.f : 0.f };
      }
      break;
    case kGetRandomPercent:
      return { static_cast<float>(RandomPercent()) };
    case kGetIsGhost:
      if (actor) {
        return { actor->IsGhost() ? 1.f : 0.f };
      }
      break;
    case kGetVATSFrontAreaFree:
      // How far the actor could walk ahead before a wall. The server knows no
      // walls, so there is always room.
      if (actor) {
        return { std::numeric_limits<float>::max() };
      }
      break;
    case kGetIsFlying:
      // Nothing the server moves flies.
      if (actor) {
        return { 0.f };
      }
      break;
    case kIsInCombat:
    case kGetCombatState: // 2, searching, is no state the server has.
      if (actor) {
        return { actor->GetFightTarget() ? 1.f : 0.f };
      }
      break;
    case kGetLineOfSight:
      // Of whoever casts at them (Dazzling Flash asks who looks at its
      // caster). That nothing stands between is the hit's to say.
      if (actor && subject.caster) {
        return { Faces(*actor, *subject.caster) ? 1.f : 0.f };
      }
      return { std::nullopt,
               "who sees whom, outside a spell that is landing" };
    case kWornHasKeyword:
      if (actor) {
        return { WornHasKeyword(*actor, formParam()) ? 1.f : 0.f };
      }
      break;
    case kGetEquippedItemType:
      if (actor) {
        return { EquippedItemType(*actor, params.firstParameter) };
      }
      break;
    case kGetActorValuePercent:
      if (actor) {
        const auto& values = actor->GetActorValues();
        switch (static_cast<espm::ActorValue>(params.firstParameter)) {
          case espm::ActorValue::Health:
            return { values.healthPercentage };
          case espm::ActorValue::Magicka:
            return { values.magickaPercentage };
          case espm::ActorValue::Stamina:
            return { values.staminaPercentage };
          default:
            return { std::nullopt,
                     "GetActorValuePercent of a value other than health, "
                     "magicka or stamina" };
        }
      }
      break;
    case kGetActorValue:
      if (actor) {
        const auto av = static_cast<espm::ActorValue>(params.firstParameter);
        if (!IsReadable(av)) {
          return { std::nullopt,
                   "GetActorValue of a value the server keeps no state of" };
        }
        return { ActorCombatValues::Get(*actor, av) };
      }
      break;
    case kIsAttackType:
      // Thornswood #9089: the type of the attack the hit names.
      if (subject.attackType) {
        return { *subject.attackType && *subject.attackType == formParam()
                   ? 1.f
                   : 0.f };
      }
      return { std::nullopt,
               "IsAttackType on a tab that is not the striker's" };
    case kGetPlayerTeammate:
      // Thornswood #9089: nobody on the server is a person's follower the
      // game's way.
      if (actor) {
        return { 0.f };
      }
      break;
    case kIsSprinting:
      if (actor) {
        return { actor->GetAnimationVariableBool("IsSprinting") ? 1.f : 0.f };
      }
      break;
    case kIsBlocking:
      // The block the server stops a blow by. The hidden perk every person
      // holds asks it before BlockMod counts (a Fortify Block, the skill
      // tree's Block).
      if (actor) {
        return { actor->IsBlockActive() ? 1.f : 0.f };
      }
      break;
    default:
      break;
  }
  return { std::nullopt,
           "condition function " + std::to_string(function) +
             " on this tab is not answered" };
}

// The same for a weapon or effect tab, read in the owner's world.
Value CallOnForm(WorldState* worldState, const ConditionRecord& condition,
                 const espm::LookupResult& perk,
                 const PerkEntryPoints::Subject& subject)
{
  auto& browser = worldState->GetEspm().GetBrowser();
  auto& cache = worldState->GetEspmCache();
  const auto params = condition.ctda.GetDefaultData();
  const uint16_t function = condition.ctda.functionIndex;
  const uint32_t formParam = perk.ToGlobalId(params.firstParameter);

  if (subject.weaponId) {
    switch (function) {
      case kHasKeyword:
        return {
          Contains(
            browser.LookupById(subject.weaponId).GetGlobalKeywordIds(cache),
            formParam)
            ? 1.f
            : 0.f
        };
      case kGetIsID:
        return { subject.weaponId == formParam ? 1.f : 0.f };
      default:
        break;
    }
  }
  if (subject.effectId) {
    switch (function) {
      case kEPMagicSpellHasKeyword:
      case kHasKeyword:
        return {
          Contains(
            browser.LookupById(subject.effectId).GetGlobalKeywordIds(cache),
            formParam)
            ? 1.f
            : 0.f
        };
      case kEPMagicSpellHasSkill: {
        const auto data =
          espm::GetData<espm::MGEF>(subject.effectId, worldState).data;
        return { static_cast<int32_t>(data.magicSkill) ==
                     static_cast<int32_t>(params.firstParameter)
                   ? 1.f
                   : 0.f };
      }
      default:
        break;
    }
  }
  return { std::nullopt,
           "condition function " + std::to_string(function) +
             " on a weapon or spell tab is not answered" };
}

// Thornswood #9672. The same for a reference tab: its lock, which the
// server keeps (MpObjectReference::ReadLock).
Value CallOnReference(const ConditionRecord& condition,
                      const PerkEntryPoints::Subject& subject)
{
  const MpObjectReference& reference = *subject.reference;
  switch (condition.ctda.functionIndex) {
    case kGetLocked:
      return { reference.IsLocked() ? 1.f : 0.f };
    case kGetLockLevel:
      return { static_cast<float>(
        reference.HasLock() ? reference.GetLockLevel() : 0) };
    default:
      break;
  }
  return { std::nullopt,
           "condition function " +
             std::to_string(condition.ctda.functionIndex) +
             " on a reference tab is not answered" };
}

struct Answer
{
  Holds holds = Holds::kYes;
  std::string why;
};

Answer One(WorldState* worldState, const ConditionRecord& condition,
           const espm::LookupResult& perk,
           const PerkEntryPoints::Subject& subject)
{
  const auto flags = static_cast<uint8_t>(condition.ctda.GetFlags());
  if (flags &
      (static_cast<uint8_t>(CTDA::Flags::UseGlobal) |
       static_cast<uint8_t>(CTDA::Flags::SwapSubject) |
       static_cast<uint8_t>(CTDA::Flags::UsePackData))) {
    return { Holds::kUnknown,
             "a condition that compares a global, swaps its subject or reads "
             "package data" };
  }
  // Thornswood #9889: the Target of a landing effect's conditions is its
  // caster (Odin asks the caster for the Master of the Mind perk).
  if (condition.ctda.runOnType == CTDA::RunOnTypeFlags::Target &&
      subject.caster) {
    PerkEntryPoints::Subject onCaster =
      PerkEntryPoints::Subject::Actor(*subject.caster);
    const Value value = Call(condition, perk, onCaster);
    if (!value.value) {
      return { Holds::kUnknown, value.why };
    }
    return { CTDA::Compare(*value.value, condition.ctda.GetOperator(),
                           condition.ctda.comparisonValue)
               ? Holds::kYes
               : Holds::kNo };
  }
  if (condition.ctda.runOnType != CTDA::RunOnTypeFlags::Subject) {
    return { Holds::kUnknown,
             "a condition run on another reference than its tab's" };
  }
  const Value value = subject.actor ? Call(condition, perk, subject)
    : subject.reference             ? CallOnReference(condition, subject)
                        : CallOnForm(worldState, condition, perk, subject);
  if (!value.value) {
    return { Holds::kUnknown, value.why };
  }
  return { CTDA::Compare(*value.value, condition.ctda.GetOperator(),
                   condition.ctda.comparisonValue)
             ? Holds::kYes
             : Holds::kNo };
}

// A list of conditions the game's way: an OR joins a condition to the next,
// and the groups that makes must all hold.
Answer All(WorldState* worldState,
           const std::vector<ConditionRecord>& conditions,
           const espm::LookupResult& perk,
           const PerkEntryPoints::Subject& subject)
{
  Answer result;
  Answer group{ Holds::kNo, {} };
  bool groupOpen = false;
  for (size_t i = 0; i < conditions.size(); ++i) {
    const Answer one = One(worldState, conditions[i], perk, subject);
    if (!groupOpen) {
      group = { Holds::kNo, {} };
      groupOpen = true;
    }
    if (one.holds == Holds::kYes) {
      group = { Holds::kYes, {} };
    } else if (one.holds == Holds::kUnknown && group.holds != Holds::kYes) {
      group = one;
    }
    const bool orNext = (static_cast<uint8_t>(conditions[i].ctda.GetFlags()) &
                         static_cast<uint8_t>(CTDA::Flags::OR)) != 0;
    if (!orNext || i + 1 == conditions.size()) {
      groupOpen = false;
      if (group.holds == Holds::kNo) {
        return group;
      }
      if (group.holds == Holds::kUnknown) {
        result = group;
      }
    }
  }
  return result;
}

void LogOnce(uint32_t perkId, const std::string& why)
{
  static std::set<std::pair<uint32_t, std::string>> logged;
  if (logged.insert({ perkId, why }).second) {
    spdlog::info("PerkEntryPoints: perk {:#x} left out of a hit: {}", perkId,
                 why);
  }
}

}

namespace PerkEntryPoints {

bool SelfEffectConditionsHold(
  const MpActor& caster, const espm::LookupResult& spell,
  const std::vector<espm::ConditionRecord>& conditions)
{
  return All(caster.GetParent(), conditions, spell, Subject::Actor(caster))
    .holds == Holds::kYes;
}

bool LandingConditionsHold(
  const MpActor& caster, const MpActor& target,
  const espm::LookupResult& conditionsOf, uint32_t effectId,
  const std::vector<espm::ConditionRecord>& conditions, const Landed& landed)
{
  Subject subject = Subject::Actor(target);
  subject.caster = &caster;
  subject.landed = &landed;
  const Answer answer =
    All(target.GetParent(), conditions, conditionsOf, subject);
  if (answer.holds == Holds::kUnknown) {
    static std::set<std::pair<uint32_t, std::string>> logged;
    if (logged.insert({ effectId, answer.why }).second) {
      spdlog::warn("PerkEntryPoints: magic effect {:x} does not land on the "
                   "server: {}",
                   effectId, answer.why);
    }
  }
  return answer.holds == Holds::kYes;
}

bool HasKeyword(const MpActor& actor, uint32_t keywordId)
{
  return Contains(ActorKeywords(actor), keywordId);
}

bool IsFighting(const MpActor& a, const MpActor& b)
{
  // As long as a server NPC fights back (MpActor::RecordServerCombatTarget).
  constexpr auto kFightLasts = std::chrono::seconds(30);
  const auto now = std::chrono::steady_clock::now();
  const auto strikes = [&](const MpActor& one, const MpActor& other) {
    const auto struck = one.GetLastHitTime(other.GetFormId());
    return one.GetFightTarget() == other.GetFormId() ||
      (struck != std::chrono::steady_clock::time_point() &&
       now - struck < kFightLasts);
  };
  return strikes(a, b) || strikes(b, a);
}

bool IsCommanded(const MpActor& actor)
{
  return IsSummon(actor);
}

std::optional<uint32_t> LevelOf(const MpActor& actor)
{
  // A person stays at the level the starting save has, 1: the client turns
  // the game's level experience off.
  constexpr uint32_t kPersonLevel = 1;
  if (actor.IsCreatedAsPlayer()) {
    return kPersonLevel;
  }
  const auto stats = EvaluateTemplateNoThrow<espm::NPC_::UseStats>(
    actor.GetParent(), actor.GetBaseId(), actor.GetTemplateChain(),
    [](const auto&, const auto& npcData) { return npcData; }, nullptr);
  if (!stats) {
    return std::nullopt;
  }
  if (!stats->pcLevelMult) {
    return stats->level;
  }
  // PC Level Mult: a thousandth of the record's level times the person's,
  // no lower than the calc range's first number and, when it has a second,
  // no higher than that.
  uint32_t level = std::max<uint32_t>(kPersonLevel * stats->level / 1000, 1);
  level = std::max<uint32_t>(level, stats->calcMinLevel);
  if (stats->calcMaxLevel) {
    level = std::min<uint32_t>(level, stats->calcMaxLevel);
  }
  return level;
}

bool ActivateEntryHolds(const MpActor& owner, uint32_t perkId,
                        const MpObjectReference& target)
{
  WorldState* worldState = owner.GetParent();
  if (!worldState || !perkId) {
    return false;
  }
  const auto perk = worldState->GetEspm().GetBrowser().LookupById(perkId);
  const auto record = espm::Convert<espm::PERK>(perk.rec);
  if (!record) {
    return false;
  }
  const std::vector<Subject> tabs = { Subject::Actor(owner),
                                      Subject::Reference(target) };
  for (const auto& effect :
       record->GetData(worldState->GetEspmCache()).entryPoints) {
    if (effect.entryPoint != static_cast<uint8_t>(EntryPoint::kActivate)) {
      continue;
    }
    Answer answer;
    for (size_t t = 0; t < effect.tabs.size(); ++t) {
      if (effect.tabs[t].empty()) {
        continue;
      }
      if (t >= tabs.size()) {
        answer = { Holds::kUnknown,
                   "a condition tab an activation has no subject for" };
        break;
      }
      const Answer tab = All(worldState, effect.tabs[t], perk, tabs[t]);
      if (tab.holds == Holds::kNo) {
        answer = tab;
        break;
      }
      if (tab.holds == Holds::kUnknown) {
        answer = tab;
      }
    }
    if (answer.holds == Holds::kYes) {
      return true;
    }
    if (answer.holds == Holds::kUnknown) {
      LogOnce(perkId, answer.why);
    }
  }
  return false;
}

std::vector<std::pair<uint32_t, uint8_t>> PerksOf(const MpActor& actor)
{
  WorldState* worldState = actor.GetParent();
  if (!worldState) {
    return {};
  }
  const auto perks = EvaluateTemplateNoThrow<espm::NPC_::UseSpelllist>(
    worldState, actor.GetBaseId(), actor.GetTemplateChain(),
    [&](const auto& npcLookupResult, const auto& npcData) {
      std::vector<std::pair<uint32_t, uint8_t>> held;
      for (const auto& perk : npcData.perks) {
        held.push_back({ npcLookupResult.ToGlobalId(perk.formId), perk.rank });
      }
      return held;
    },
    nullptr);
  return perks.value_or(std::vector<std::pair<uint32_t, uint8_t>>{});
}

float Apply(EntryPoint entryPoint, const MpActor& owner,
            const std::vector<Subject>& tabs, float value)
{
  WorldState* worldState = owner.GetParent();
  if (!worldState) {
    return value;
  }
  auto& browser = worldState->GetEspm().GetBrowser();
  auto& cache = worldState->GetEspmCache();

  struct Entry
  {
    uint32_t perkId = 0;
    espm::PERK::EntryPointEffect effect;
  };
  std::vector<Entry> entries;
  for (const auto& [perkId, rank] : PerksOf(owner)) {
    const auto perk = browser.LookupById(perkId);
    const auto record = espm::Convert<espm::PERK>(perk.rec);
    if (!record) {
      continue;
    }
    for (auto& effect : record->GetData(cache).entryPoints) {
      if (effect.entryPoint != static_cast<uint8_t>(entryPoint) ||
          effect.rank >= rank) {
        continue;
      }
      Answer answer;
      for (size_t t = 0; t < effect.tabs.size(); ++t) {
        if (effect.tabs[t].empty()) {
          continue;
        }
        if (t >= tabs.size()) {
          answer = { Holds::kUnknown,
                     "a condition tab the hit has no subject for" };
          break;
        }
        const auto withDagger = WithDagger(perkId, perk, effect.tabs[t]);
        const Answer tab =
          All(worldState, withDagger ? *withDagger : effect.tabs[t], perk,
              tabs[t]);
        if (tab.holds == Holds::kNo) {
          answer = tab;
          break;
        }
        if (tab.holds == Holds::kUnknown) {
          answer = tab;
        }
      }
      if (answer.holds == Holds::kNo) {
        continue;
      }
      if (answer.holds == Holds::kUnknown) {
        LogOnce(perkId, answer.why);
        continue;
      }
      entries.push_back({ perkId, std::move(effect) });
    }
  }

  std::stable_sort(entries.begin(), entries.end(),
                   [](const Entry& a, const Entry& b) {
                     return a.effect.priority < b.effect.priority;
                   });

  for (const auto& [perkId, effect] : entries) {
    const auto& v = effect.values;
    const bool oneNumber = effect.dataType == 1 && v.size() >= 1;
    const bool byValue = effect.dataType == 2 && v.size() >= 2;
    auto ownerValue = [&] {
      return ActorCombatValues::Get(
        owner, static_cast<espm::ActorValue>(static_cast<int32_t>(v[0])));
    };
    switch (effect.function) {
      case kSetValue:
        if (oneNumber) {
          value = v[0];
          continue;
        }
        break;
      case kAddValue:
        if (oneNumber) {
          value += v[0];
          continue;
        }
        break;
      case kMultiplyValue:
        if (oneNumber) {
          value *= v[0];
          continue;
        }
        break;
      case kAddActorValueMult:
        if (byValue) {
          value += ownerValue() * v[1];
          continue;
        }
        break;
      case kSetToActorValueMult:
        if (byValue) {
          value = ownerValue() * v[1];
          continue;
        }
        break;
      case kMultiplyActorValueMult:
        if (byValue) {
          value *= ownerValue() * v[1];
          continue;
        }
        break;
      case kMultiplyOnePlusActorValueMult:
        if (byValue) {
          value *= 1.f + ownerValue() * v[1];
          continue;
        }
        break;
      default:
        break;
    }
    LogOnce(
      perkId,
      "entry function " + std::to_string(effect.function) +
        (effect.function == kAddRangeToValue ? " (a random amount)" : "") +
        " with data of type " + std::to_string(effect.dataType));
  }
  return value;
}

}
