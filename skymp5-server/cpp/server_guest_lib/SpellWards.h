#pragma once
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <utility>

class MpActor;
namespace espm {
struct LookupResult;
}

// THORNSWOOD (Thornswood #10535). A ward held in a hand stops the spells that
// come at its holder from the front until it breaks. How much it stops is the
// magnitude of its spell (Lesser 50, Steadfast 100, Greater 250), and what it
// has stopped comes back as fast as the spell says. The spell that breaks it
// goes on with what is left. Arrows and blades never meet it. Until this the
// server worked out every spell's damage without asking for one.
namespace SpellWards {

// What one hand holds up, for as long as it streams that spell.
struct Raised
{
  uint64_t streamId = 0;
  float strength = 0.f;
};

struct State
{
  std::array<std::optional<Raised>, 2> hands;
  // What has been stopped and has not come back yet, as it was at spentAt.
  // Letting go of a ward does not mend it. Breaking it does: that one is
  // gone, and the next one raised is whole.
  float spent = 0.f;
  float comesBackPerSecond = 0.f;
  std::chrono::system_clock::time_point spentAt{};
  // When a stream last reached the ward, by its caster and spell.
  std::map<std::pair<uint32_t, uint32_t>,
           std::chrono::system_clock::time_point>
    streamsMet;
};

// What a spell came to at a ward.
struct Met
{
  float stopped = 0.f; // how much of it
  float left = 0.f;    // how much the ward can still stop, 0 when it broke
  float damage = 0.f;  // what goes on to the holder
  [[nodiscard]] bool Broke() const { return left <= 0.f; }
};

bool IsWard(const espm::LookupResult& cast, MpActor& caster);

// The stream that hand has begun is a ward's.
void Raise(MpActor& caster, size_t hand, uint64_t streamId,
           const espm::LookupResult& cast);

// How much the wards the actor holds can still stop, 0 with none.
float PowerOf(MpActor& actor);

// The spell reaches somebody who faces it. Nothing when no ward is up, or
// when the spell does its target no harm. One that harms without damage
// (Fear, Paralyze) weighs what it costs to cast.
std::optional<Met> Meet(MpActor& caster, MpActor& holder, uint32_t spellId,
                        float damage);

}
