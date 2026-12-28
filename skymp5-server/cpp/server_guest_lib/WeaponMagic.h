#pragma once
#include <cstddef>
#include <cstdint>
#include <vector>

#include "Inventory.h"
#include "libespm/SPEL.h"

class MpActor;

// THORNSWOOD (Thornswood #10528, #10529). What a weapon does beside its own
// damage: the enchantment on it, and the poison on its blade. The server works
// out every blow, and it counted only the weapon's own damage, so a fire sword
// was a plain sword and a poisoned one gave the target nothing.
namespace WeaponMagic {

// One effect that lands on whoever the weapon struck.
struct Landing
{
  // The enchantment or the poison, by its record or the id it was made under.
  uint32_t sourceId = 0;
  uint32_t effectId = 0;
  espm::SPEL::EFIT item;
};

// Of the weapon's enchantment, and of the poison on it, the effects whose
// conditions the target meets. Nothing for a weapon that has none.
std::vector<Landing> OfEnchantment(const MpActor& striker,
                                   const MpActor& target,
                                   const Inventory::Entry& weapon);
std::vector<Landing> OfPoison(const MpActor& striker, const MpActor& target,
                              const Inventory::Entry& weapon);

// The health the effects take at the blow: a fire enchantment's damage for its
// whole time, as a spell's (TES5DamageFormula), and a poison's Damage Health.
// A poison that lingers is not in it: it takes its health second by second.
float EnchantmentDamage(const MpActor& striker, const MpActor& target,
                        const std::vector<Landing>& landing);
float PoisonDamage(const MpActor& striker, const MpActor& target,
                   const std::vector<Landing>& landing);

// The stamina a frost enchantment takes beside the health, and the magicka a
// shock one does.
void TakeSecondValue(MpActor& striker, MpActor& target,
                     const Landing& landing);

// Everything else a poison does. It may freeze or frighten the target, which
// the gamemode is asked about, so either may be out of the world afterwards.
void LandPoison(MpActor& striker, MpActor& target,
                const std::vector<Landing>& landing);

// The person puts a poison from the pack on the weapon in that hand (0 left,
// 1 right). The bottle is spent and the weapon keeps the poison for its next
// blow. False, with nothing changed, when they have no such poison or hold no
// such weapon, or when it has one on it already.
bool PutPoisonOn(MpActor& person, uint32_t poisonId, uint32_t weaponId,
                 size_t hand);

// A blow with the weapon in that hand took one use of its poison off it.
void SpendPoison(MpActor& striker, size_t hand);

}
