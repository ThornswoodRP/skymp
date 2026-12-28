#pragma once
#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

class MpActor;
class MpObjectReference;
namespace espm {
struct ConditionRecord;
struct LookupResult;
}

/*
  THORNSWOOD PATCH (Thornswood #8432). THE PERKS AN ACTOR HOLDS, ON A BLOW OR
  A SPELL THE SERVER WORKS OUT.

  The game changes a blow or a spell through the perks the attacker and the
  target hold: each perk's entry point effects (PERK PRKE type 2) change one
  number when their conditions hold. The server works out every hit itself
  (TES5DamageFormula), and it held no perk of anybody, so none of them changed
  a hit: a creature's crExtraDamage (its own blows 1.12 to 2.5 times), an
  NPC's Bone Breaker, Augmented Flames or Savage Strike, a dragon's halved
  damage from anybody who is not a person (crDragonResistNPCs, by the
  PlayerKeyword the Player record gives every person), and the game's two
  hidden perks every person holds, which make a Fortify enchantment or potion
  count.

  What an actor holds: the perks of its base record (PRKR), through its
  templates the way the game takes them (Use Spell List). A person's base is
  the Player record, so a person holds that record's twelve; a person never
  earns one, because the client turns the game's skill and level experience
  off (skymp5-client DisableSkillAdvanceService).

  Measured on Skyrim.esm and Update.esm, 7 Dec 2026: 7993 PRKR entries on
  NPC_ records name 105 perks; the effects among them on these entry points
  ask 12 condition functions, all answered below. An entry applies when the
  actor holds the perk at a rank above the entry's own (PRKR ranks are 1),
  and every tab's conditions hold, each tab running on its own subject (the
  perk's owner, the weapon or spell, the other actor). A condition the server
  cannot answer (GetActorValue of a value the server keeps no state of; a
  condition run on another reference than its tab's) leaves the entry out,
  and the log says which perk and why, once.

  The function changes the number: Set, Add, Multiply, or by one of the
  owner's values (the hidden perks multiply by 1 + value x 0.01). Entries go
  in their priority's order, the lower first; every one measured on these
  entry points multiplies, so the order changes nothing for them, but those
  on a critical hit's chance (Thornswood #9089: Bladesman sets it to 10).
*/
namespace PerkEntryPoints {

// The entry points a hit reads (the PERK DATA's first byte).
enum class EntryPoint : uint8_t
{
  // Thornswood #9063: Calculate Weapon Damage (Skyrim.esm SilverPerk: a
  // silver weapon's +20 on the undead), Mod Sneak Attack Mult, Mod Bashing
  // Damage, Mod Percent Blocked and Mod Armor Rating.
  kCalculateWeaponDamage = 0,
  // Thornswood #9089: a critical hit's chance and damage, by the attacker's
  // perks (Bladesman, Deep Wounds, Critical Shot), and its chance again by
  // the target's.
  kCalculateMyCriticalHitChance = 1,
  kCalculateMyCriticalHitDamage = 2,
  kModEnemyCriticalHitChance = 17,
  kModSneakAttackMult = 18,
  kModBashingDamage = 26,
  kModPowerAttackDamage = 28,
  // Thornswood #9672: Activate (Odin's Ondusi's Opening and Unhinging: the
  // perk their effect gives opens a lock, its tabs the perk's owner and the
  // reference they press).
  kActivate = 14,
  kModSpellMagnitude = 29,
  kModAttackDamage = 35,
  kModIncomingDamage = 36,
  kModTargetDamageResistance = 37,
  kModPercentBlocked = 39,
  kModArmorRating = 85,
};

// Thornswood #10588. What of one cast has landed on an actor so far: each
// effect, and the keywords of them all.
struct Landed
{
  std::vector<uint32_t> effects;
  std::vector<uint32_t> keywords;
};

// What one condition tab runs on: an actor, a weapon (its global id, the
// unarmed record 0x1f4 for a blow with no weapon), or a magic effect (its
// global id).
struct Subject
{
  static Subject Actor(const MpActor& actor)
  {
    Subject s;
    s.actor = &actor;
    return s;
  }
  // Thornswood #9089: the actor whose blow this is. attackType is the type
  // of the attack it strikes with (a keyword's global id), 0 when that has
  // none or the blow is no attack of its race, as a shot is not.
  static Subject Striker(const MpActor& actor, uint32_t attackType)
  {
    Subject s = Actor(actor);
    s.attackType = attackType;
    return s;
  }
  static Subject Weapon(uint32_t weaponId)
  {
    Subject s;
    s.weaponId = weaponId;
    return s;
  }
  // Thornswood #9063: an armour piece's tab (Mod Armor Rating) reads its
  // form the way a weapon's does (HasKeyword, GetIsID).
  static Subject Item(uint32_t itemId) { return Weapon(itemId); }
  static Subject Effect(uint32_t effectId)
  {
    Subject s;
    s.effectId = effectId;
    return s;
  }
  // Thornswood #9672: the reference an Activate entry's tab runs on, whose
  // lock GetLocked and GetLockLevel read.
  static Subject Reference(const MpObjectReference& reference)
  {
    Subject s;
    s.reference = &reference;
    return s;
  }

  const MpActor* actor = nullptr;
  uint32_t weaponId = 0;
  uint32_t effectId = 0;
  const MpObjectReference* reference = nullptr;

  // Thornswood #9889: for a spell's effect landing on actor. Who cast it,
  // the "Target" its conditions can run on, and those of this cast's effects
  // that already landed on actor, which HasMagicEffect and
  // HasMagicEffectKeyword read beside those that are on the actor.
  const MpActor* caster = nullptr;
  const Landed* landed = nullptr;
  std::optional<uint32_t> attackType;
};

// value after the effects on entryPoint of every perk owner holds. tabs are
// the subjects of the entry point's tabs, tab 0 first (the owner):
//   Mod Attack Damage, Mod Power Attack Damage, Mod Target Damage
//     Resistance: the attacker, the weapon, the target;
//   Mod Incoming Damage: the target, the attacker, the attacker's weapon;
//   Mod Spell Magnitude: the caster, the effect, the target;
//   Calculate Weapon Damage, Mod Sneak Attack Mult: the attacker, the
//     weapon, the target;
//   Calculate My Critical Hit Chance and Damage: the attacker, the weapon,
//     the target;
//   Mod Enemy Critical Hit Chance: the target, the weapon, the attacker;
//   Mod Bashing Damage: the attacker, the weapon;
//   Mod Percent Blocked: the blocker;
//   Mod Armor Rating: the wearer, the armour piece.
float Apply(EntryPoint entryPoint, const MpActor& owner,
            const std::vector<Subject>& tabs, float value);

// The perks the actor holds: global id and rank.
std::vector<std::pair<uint32_t, uint8_t>> PerksOf(const MpActor& actor);

// Thornswood #9672. Whether perkId, which the owner holds for now through a
// spell's effect (MpActor::GiveSpellPerk), has an Activate entry whose tabs
// hold for the owner pressing target. A condition the server cannot answer
// leaves the entry out, as on a hit.
bool ActivateEntryHolds(const MpActor& owner, uint32_t perkId,
                        const MpObjectReference& target);

// Conditions on a self-cast effect run on the caster.
bool SelfEffectConditionsHold(
  const MpActor& caster, const espm::LookupResult& spell,
  const std::vector<espm::ConditionRecord>& conditions);

// Thornswood #9889. Whether the conditions of a spell's effect hold as the
// spell caster cast lands on target. conditionsOf is the record that lists
// them: the spell, or the magic effect, which has conditions of its own.
// landed is what of this cast landed on target before this one: Odin's
// Simulacrum first lands an effect that tries the target's level, and copies
// the target only when that one holds. A condition the server cannot answer
// keeps the effect from landing, and the log says which effect and why, once.
bool LandingConditionsHold(
  const MpActor& caster, const MpActor& target,
  const espm::LookupResult& conditionsOf, uint32_t effectId,
  const std::vector<espm::ConditionRecord>& conditions, const Landed& landed);

// The actor's level: a person's is 1, an NPC's its record's, and one whose
// record multiplies the person's level is that, inside the record's range.
// Nothing for an actor whose record does not read.
std::optional<uint32_t> LevelOf(const MpActor& actor);

// THORNSWOOD (Thornswood #9919). The same answers the conditions above give,
// for the functions of scripts: HasKeyword as the actor's race and record
// say, and IsCommandedActor, a creature somebody summoned.
bool HasKeyword(const MpActor& actor, uint32_t keywordId);
// Thornswood #10532. Whether the two are fighting: one struck the other in the
// last half minute. The game's IsHostileToActor in a spell's conditions, which
// keeps a heal over an area (Call to Arms) from whoever its caster fights.
bool IsFighting(const MpActor& a, const MpActor& b);
bool IsCommanded(const MpActor& actor);

}
