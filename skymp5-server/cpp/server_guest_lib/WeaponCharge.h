#pragma once
#include <cstddef>
#include <cstdint>
#include <optional>

#include "Inventory.h"

class MpActor;
class WorldState;

// THORNSWOOD (Thornswood #10528). The charge of an enchanted weapon, in the
// game's own numbers. The server lands the enchantment, so it counts what each
// blow takes; until this nobody did, and a weapon's enchantment never ran out.
//
// An entry's chargePercent is the charge left, in points (the game's
// ExtraCharge). None is a full weapon, 0 an empty one.
namespace WeaponCharge {

struct Charge
{
  // What a full one holds, and what one blow takes.
  float most = 0.f;
  float cost = 0.f;
  float left = 0.f;

  bool EnoughForABlow() const { return left >= cost; }
};

// None for a weapon that never runs out: one with no enchantment, one whose
// record holds no charge (Keening, the bound weapons), one whose enchantment
// costs nothing (Mehrunes' Razor), and a staff, which casts and strikes no
// blow.
std::optional<Charge> Of(WorldState& worldState,
                         const Inventory::Entry& weapon);

// A blow with the weapon in that hand (0 left, 1 right). False when it has too
// little charge for its enchantment to land; otherwise the blow's cost is
// taken. Only people's weapons run out.
bool SpendOnBlow(MpActor& striker, size_t hand);

// Tells the person's game what the weapon in that hand has left. Their game
// takes its own cost off at every blow it sees, the server's only at those
// that land.
void Tell(MpActor& person, size_t hand);

// The person used a filled soul gem on a weapon. `hand` is where the weapon is
// (0 left, 1 right, none for one in the pack, of which `chargeBefore` tells
// two alike apart). The gem is spent, or emptied when it can be filled again.
// False, with nothing changed, when they hold no such gem or weapon, or the
// weapon is full.
bool Refill(MpActor& person, uint32_t gemId, uint8_t soul, uint32_t weaponId,
            uint32_t enchantmentId, std::optional<size_t> hand,
            std::optional<float> chargeBefore);

}
