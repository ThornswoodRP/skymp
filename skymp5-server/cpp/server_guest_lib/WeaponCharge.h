#pragma once
#include <chrono>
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

  // Thornswood #10579. A staff casts its enchantment and strikes no blow with
  // it: cost is what one cast takes, or a second of one that is held.
  bool isStaff = false;
  bool isHeld = false;

  bool EnoughForOne() const { return left >= cost; }
};

// None for a weapon that never runs out: one with no enchantment, one whose
// record holds no charge (Keening, the bound weapons) and one whose enchantment
// costs nothing (Mehrunes' Razor). It costs its wielder less the better they
// are at its school; with nobody named it is what it costs the unskilled.
// (Thornswood #10772: until then only a staff did.)
std::optional<Charge> Of(WorldState& worldState,
                         const Inventory::Entry& weapon,
                         const MpActor* wielder = nullptr);

// A blow with the weapon in that hand (0 left, 1 right). False when it has too
// little charge for its enchantment to land; otherwise the blow's cost is
// taken. Only people's weapons run out.
bool SpendOnBlow(MpActor& striker, size_t hand);

// A cast of the staff in that hand. False when it has too little charge, and
// then nothing is cast; otherwise the cast's cost is taken. One that is held
// needs only some charge to begin, and SpendOnStream takes its cost. Only
// people's staves run out.
bool SpendOnCast(MpActor& caster, size_t hand);

// The staff in that hand has begun this stream (MpActor::BeginSpellStream),
// which takes its cost for as long as it is held and ends when the staff is
// empty.
void CountStream(MpActor& caster, size_t hand, uint64_t streamId);

// Takes what the staff's stream in that hand has cost since it was last asked.
// Nothing when that hand streams from no staff.
void SpendOnStream(MpActor& caster, size_t hand,
                   std::chrono::system_clock::time_point now);

// Ends that hand's stream when the staff it came from is no longer there.
void EndStreamOfStaffPutAway(MpActor& caster, size_t hand,
                             std::chrono::system_clock::time_point now);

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
