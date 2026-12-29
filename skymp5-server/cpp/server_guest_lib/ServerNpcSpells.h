#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

class MpActor;

// THORNSWOOD (Thornswood #10536). What a server NPC can cast. Until this the
// server had no way to have an NPC cast at all: a warlock walked up to
// whoever it fought and hit them with its dagger. Its own spells come from
// its record's spell list, as the game's do, and a staff in its hand casts
// its enchantment.
namespace ServerNpcSpells {

enum class Kind : uint8_t
{
  Bolt,   // aimed, one at a time, at one target
  Stream, // aimed, for as long as it is held
  Area,   // aimed, and reaches everybody round where it lands
  Heal,   // its caster's health
  Ward,
  Armour, // Oakflesh and its kind
  Summon,
  Other // a spell the server has no use for in an NPC's hands
};

const char* NameOf(Kind kind);

struct Spell
{
  uint32_t spellId = 0;
  Kind kind = Kind::Other;
  // As a cast numbers them: 0 left, 1 right.
  size_t hand = 0;
  // Held (a stream, a ward, Healing) rather than cast once.
  bool isHeld = false;
  // A staff's enchantment, cast by the staff and not from the spell list.
  bool isStaff = false;
  // How far off it is cast at somebody, 0 for one its caster casts on itself.
  float range = 0.f;
  // How fast it flies there, 0 when nothing does.
  float speed = 0.f;
  // Seconds it takes to charge.
  float charge = 0.f;
};

// The events a race's behaviour graph plays casting with, for one hand.
struct Animations
{
  const char* aimed = nullptr;       // begins a spell cast once
  const char* self = nullptr;        // the same, on oneself
  const char* aimedStream = nullptr; // begins one that is held
  const char* selfStream = nullptr;
  const char* ward = nullptr;
  const char* ready = nullptr; // it is charged
  const char* release = nullptr;
  const char* stop = nullptr; // lets go of a held one, or gives one up

  const char* BeginningOf(const Spell& spell) const;
};

// None for a race that has no way to cast from that hand.
std::optional<Animations> AnimationsOf(const MpActor& actor, size_t hand);

// The NPC's own spells it could cast as it stands: its race can play them,
// and the hand each needs is free, or holds a one-handed weapon it can put
// away for it. A leveled list gives the same NPC the same spells each time.
std::vector<Spell> Of(const MpActor& actor);

}
