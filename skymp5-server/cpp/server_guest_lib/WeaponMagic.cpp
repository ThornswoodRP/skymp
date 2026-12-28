#include "WeaponMagic.h"

#include "MagicEffectScripts.h"
#include "MpActor.h"
#include "PerkEntryPoints.h"
#include "SpellLanding.h"
#include "WorldState.h"
#include "formulas/TES5DamageFormula.h"
#include "libespm/espm.h"

#include <algorithm>
#include <cmath>
#include <spdlog/spdlog.h>

namespace WeaponMagic {
namespace {
using Flags = espm::MGEF::Flags;
using Made = std::vector<Inventory::MadeEffect>;

espm::MGEF::DATA EffectOf(const MpActor& actor, uint32_t effectId)
{
  return espm::GetData<espm::MGEF>(effectId, actor.GetParent()).data;
}

std::vector<uint32_t> KeywordsOf(const MpActor& actor, uint32_t effectId)
{
  auto& world = *actor.GetParent();
  return world.GetEspm().GetBrowser().LookupById(effectId).GetGlobalKeywordIds(
    world.GetEspmCache());
}

void KeepKeywords(const MpActor& actor, uint32_t effectId,
                  std::vector<uint32_t>& landed)
{
  const auto keywords = KeywordsOf(actor, effectId);
  landed.insert(landed.end(), keywords.begin(), keywords.end());
}

// What somebody brewed or enchanted names its effects by their own ids, and
// has no conditions but the effects' own.
std::vector<Landing> OfMade(const MpActor& striker, const MpActor& target,
                            uint32_t sourceId, const Made& made)
{
  std::vector<Landing> res;
  std::vector<uint32_t> landedKeywords;
  for (const auto& effect : made) {
    if (!SpellLanding::EffectLands(striker, target, effect.effectId,
                                   effect.magnitude, landedKeywords)) {
      continue;
    }
    KeepKeywords(striker, effect.effectId, landedKeywords);
    Landing landing;
    landing.sourceId = sourceId;
    landing.effectId = effect.effectId;
    landing.item.magnitude = effect.magnitude;
    landing.item.areaOfEffect = effect.area;
    landing.item.duration = effect.duration;
    res.push_back(landing);
  }
  return res;
}

std::vector<Landing> OfRecord(const MpActor& striker, const MpActor& target,
                              const espm::LookupResult& source,
                              const std::vector<espm::SPEL::Effect>& effects)
{
  std::vector<Landing> res;
  std::vector<uint32_t> landedKeywords;
  for (const auto& effect : effects) {
    if (!SpellLanding::Lands(striker, target, source, effect,
                             landedKeywords)) {
      continue;
    }
    const auto effectId = source.ToGlobalId(effect.effectFormId);
    KeepKeywords(striker, effectId, landedKeywords);
    res.push_back({ source.ToGlobalId(source.rec->GetId()), effectId,
                    *effect.effectItem });
  }
  return res;
}

bool TakesHealth(const espm::MGEF::DATA& effect)
{
  return effect.primaryAV == espm::ActorValue::Health &&
    (effect.IsFlagSet(Flags::Hostile) || effect.IsFlagSet(Flags::Detrimental));
}

// A poison meets the target's resistance to poison, not to magic.
float PoisonStrength(const MpActor& target, const espm::MGEF::DATA& effect,
                     float magnitude)
{
  return magnitude *
    TES5DamageFormula::ValueResistanceMult(target, effect.resistValue);
}

bool TakesHealthAtOnce(const espm::MGEF::DATA& effect, const Landing& landing)
{
  return TakesHealth(effect) && landing.item.duration == 0 &&
    effect.effectType == espm::MGEF::EffectType::ValueMod;
}

bool SetPoison(MpActor& person, size_t hand, std::optional<uint32_t> poisonId,
               std::optional<uint32_t> uses,
               const std::optional<Inventory::Made>& made)
{
  if (!person.EditHeldWeapon(hand, [&](Inventory::Entry& e) {
        e.poisonId = poisonId;
        e.poisonCount = uses;
        e.madePoison = made;
      })) {
    return false;
  }
  person.SendInventoryUpdate();
  return true;
}
}

std::vector<Landing> OfEnchantment(const MpActor& striker,
                                   const MpActor& target,
                                   const Inventory::Entry& weapon)
{
  auto& world = *striker.GetParent();
  if (!striker.CanHarm(target)) {
    return {};
  }
  if (weapon.madeEnchantment) {
    return weapon.madeEnchantment->weapon
      ? OfMade(striker, target, weapon.enchantmentId.value_or(0),
               weapon.madeEnchantment->effects)
      : std::vector<Landing>();
  }
  const auto& browser = world.GetEspm().GetBrowser();
  const auto record = browser.LookupById(weapon.baseId);
  const auto* base = espm::Convert<espm::WEAP>(record.rec);
  if (!base) {
    return {};
  }
  uint32_t enchantmentId = weapon.enchantmentId.value_or(0);
  if (!enchantmentId) {
    const auto own = base->GetData(world.GetEspmCache()).enchantmentFormId;
    enchantmentId = own ? record.ToGlobalId(own) : 0;
  }
  const auto enchantment = browser.LookupById(enchantmentId);
  if (!espm::Convert<espm::ENCH>(enchantment.rec)) {
    return {};
  }
  // A staff casts its enchantment, which lands where the cast does.
  const auto cast =
    SpellLanding::ReadHandCast(enchantment, world.GetEspmCache());
  if (!cast || cast->delivery != espm::SPEL::Delivery::Contact) {
    return {};
  }
  return OfRecord(striker, target, enchantment, cast->effects);
}

std::vector<Landing> OfPoison(const MpActor& striker, const MpActor& target,
                              const Inventory::Entry& weapon)
{
  if (!weapon.poisonId || !weapon.poisonCount.value_or(0) ||
      !striker.CanHarm(target)) {
    return {};
  }
  if (weapon.madePoison) {
    return OfMade(striker, target, *weapon.poisonId,
                  weapon.madePoison->effects);
  }
  auto& world = *striker.GetParent();
  const auto poison =
    world.GetEspm().GetBrowser().LookupById(*weapon.poisonId);
  const auto* bottle = espm::Convert<espm::ALCH>(poison.rec);
  if (!bottle) {
    return {};
  }
  return OfRecord(striker, target, poison,
                  espm::SPEL::ReadEffects(*bottle, world.GetEspmCache()));
}

float EnchantmentDamage(const MpActor& striker, const MpActor& target,
                        const std::vector<Landing>& landing)
{
  float damage = 0.f;
  for (const auto& effect : landing) {
    damage += TES5DamageFormula::EffectDamage(striker, target, effect.effectId,
                                              effect.item.magnitude,
                                              effect.item.duration);
  }
  return damage;
}

float PoisonDamage(const MpActor& striker, const MpActor& target,
                   const std::vector<Landing>& landing)
{
  float damage = 0.f;
  for (const auto& effect : landing) {
    const auto data = EffectOf(striker, effect.effectId);
    if (TakesHealthAtOnce(data, effect)) {
      damage += PoisonStrength(target, data, effect.item.magnitude);
    }
  }
  return damage;
}

void TakeSecondValue(MpActor& striker, MpActor& target, const Landing& landing)
{
  const auto effect = EffectOf(striker, landing.effectId);
  if (effect.effectType != espm::MGEF::EffectType::Dual ||
      !TakesHealth(effect) ||
      (effect.secondAV != espm::ActorValue::Stamina &&
       effect.secondAV != espm::ActorValue::Magicka)) {
    return;
  }
  const float magnitude = PerkEntryPoints::Apply(
    PerkEntryPoints::EntryPoint::kModSpellMagnitude, striker,
    { PerkEntryPoints::Subject::Actor(striker),
      PerkEntryPoints::Subject::Effect(landing.effectId),
      PerkEntryPoints::Subject::Actor(target) },
    landing.item.magnitude);
  const float taken = magnitude *
    TES5DamageFormula::ResistanceMult(target, effect.resistValue) *
    static_cast<float>(std::max(landing.item.duration, 1u)) *
    effect.secondAVWeight;
  if (std::isfinite(taken) && taken > 0.f) {
    target.DamageActorValue(effect.secondAV, taken);
  }
}

void LandPoison(MpActor& striker, MpActor& target,
                const std::vector<Landing>& landing)
{
  auto& world = *striker.GetParent();
  // Held: the gamemode is asked about some of them, and scripts run.
  const auto strikerForm = world.LookupFormById(striker.GetFormId());
  const auto targetForm = world.LookupFormById(target.GetFormId());
  const auto targetLife = target.GetRuntimeLifeIdentity();
  for (const auto& effect : landing) {
    const auto data = EffectOf(striker, effect.effectId);
    if (TakesHealthAtOnce(data, effect)) {
      continue;
    }
    espm::Effects::Effect landed;
    landed.effectId = effect.effectId;
    landed.magnitude = PoisonStrength(target, data, effect.item.magnitude);
    landed.areaOfEffect = effect.item.areaOfEffect;
    landed.duration = effect.item.duration;
    if (!std::isfinite(landed.magnitude) || landed.magnitude < 0.f) {
      continue;
    }
    // One poison twice does not add up: the later takes the earlier's place,
    // as a spell's does (SpellValues::Land).
    target.EndHeldValueChangesLike(
      data.primaryAV, data.IsFlagSet(Flags::Detrimental), effect.effectId,
      KeywordsOf(striker, effect.effectId));
    target.ApplyMagicEffect(landed, false, false, striker.GetFormId());
    if (world.LookupFormById(target.GetFormId()) == targetForm &&
        target.GetRuntimeLifeIdentity() == targetLife &&
        world.LookupFormById(striker.GetFormId()) == strikerForm) {
      world.GetMagicEffectScripts().OnEffectApplied(target, &striker, landed);
    }
    if (world.LookupFormById(target.GetFormId()) != targetForm ||
        target.GetRuntimeLifeIdentity() != targetLife ||
        world.LookupFormById(striker.GetFormId()) != strikerForm) {
      return;
    }
  }
}

bool PutPoisonOn(MpActor& person, uint32_t poisonId, uint32_t weaponId,
                 size_t hand)
{
  auto& world = *person.GetParent();
  const auto held = hand < 2 ? person.GetEquippedWeapon()[hand] : std::nullopt;
  if (!held || held->baseId != weaponId || held->poisonId) {
    return false;
  }
  const auto& entries = person.GetInventory().entries;
  const auto isPoison = [&](const Inventory::Entry& e) {
    if (e.baseId != poisonId || e.count == 0) {
      return false;
    }
    if (e.made) {
      return e.made->poison;
    }
    const auto* bottle = espm::Convert<espm::ALCH>(
      world.GetEspm().GetBrowser().LookupById(poisonId).rec);
    return bottle && bottle->GetData(world.GetEspmCache()).isPoison;
  };
  const auto bottle = std::find_if(entries.begin(), entries.end(), isPoison);
  if (bottle == entries.end()) {
    return false;
  }
  // One off the very stack, everything on it kept (OnEquipMade).
  Inventory::Entry one = *bottle;
  one.count = 1;
  if (!SetPoison(person, hand, poisonId, 1, one.made)) {
    return false;
  }
  person.RemoveItems({ one });
  spdlog::info("{:x} put the poison {:x} on {:x}", person.GetFormId(),
               poisonId, weaponId);
  return true;
}

void SpendPoison(MpActor& striker, size_t hand)
{
  const auto held =
    hand < 2 ? striker.GetEquippedWeapon()[hand] : std::nullopt;
  if (!held || !held->poisonId) {
    return;
  }
  const uint32_t left = held->poisonCount.value_or(0);
  if (left > 1) {
    SetPoison(striker, hand, held->poisonId, left - 1, held->madePoison);
  } else {
    SetPoison(striker, hand, std::nullopt, std::nullopt, std::nullopt);
  }
}

}
