#pragma once
#include "HitData.h"
#include "libespm/ActorValue.h"
#include "libespm/RACE.h"
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

class MpActor;
class WorldState;
namespace espm {
struct LookupResult;
}

/*
  THORNSWOOD PATCH (Thornswood #8416). WHAT AN ACTOR'S VALUES READ WHEN THE
  SERVER WORKS OUT A HIT.

  The server works out every weapon and spell hit itself (TES5DamageFormula),
  and it read none of the attacker's or the target's own values, so nothing
  that sets one changed a hit: the skill tree's Might, Resilience, Ward and
  Toughness, a drunk Resist or Fortify potion, a race's resistance, a worn
  ring of Fire Resistance. The game's own damage reads them as actor values,
  and this is where the server reads the same ones, from what the server
  holds:

    the value's own start: 1 for AttackDamageMult, a skill's level for the
      eighteen skills (Thornswood #8432: the base record's, with the race's
      boost when the actor's race is not the record's), 0 for every other
      value this is asked about (the game's own start for them);
    the abilities (SPEL of type Ability) of the actor's race and of its base
      record, through the base record's templates;
    the constant effects of the enchantments on the armour it wears, the
      record's own (EITM) or one made at an arcane enchanter;
    the timed effects of what it ate or drank, for their duration
      (MpActor::GetHeldValueDelta);
    what the gamemode puts on it (MpActor::SetGamemodeValueAdds, the
      valueAdds property): Thornswood's skill tree and needs.

  An effect counts when it is a Value Modifier or Peak Value Modifier on the
  value, and takes its magnitude away when it is detrimental (Weakness to
  Fire), as the game does.
*/
namespace ActorCombatValues {

float Get(const MpActor& actor, espm::ActorValue av);

// The value named, by the engine's own name for it (libespm's ActorValue,
// which is also Papyrus's and the client's), case ignored. The two values
// whose names carry a second name ("HealRateMult_or_...") answer to either.
// std::nullopt for a name the engine does not have, and for "None".
std::optional<espm::ActorValue> FromName(std::string_view name);

// The engine's own name for av, as FromName reads it back; empty for None
// and anything out of range.
std::string_view NameOf(espm::ActorValue av);

// The gamemode's additions by name, as the valueAdds property is written,
// as values. A name the engine does not have, and a number that is not
// finite, are refused with a throw that names them, and nothing is taken; a
// 0 is left out; two names of one value add up.
std::map<espm::ActorValue, float> AddsFromNames(
  const std::vector<std::pair<std::string, double>>& named);

/*
  THORNSWOOD PATCH (Thornswood #9063). WHAT A BLOW WAS STRUCK WITH, AND HOW
  BIG ITS STRIKER IS.

  The game's hit (HitData::Populate) keeps the attack the striker was making:
  its race's attack data (RACE ATKD and ATKE), which multiplies the blow (a
  Nord's power attacks 2, a dual power attack 1.5, a shield bash 0.5) and
  says the hand it swings (the Left flag). The server had no attack, only the
  client's power and bash flags, and doubled every power attack. The hit now
  names its attack (HitData::attackEvent) and these read it from the
  striker's race. A bow or crossbow shot has none, as in the game: the arrow
  is the blow.

  The game's reach and a blow are also multiplied by how big the striker is
  (TESObjectREFR::GetScale): the reference's own scale (XSCL), its race's
  height for its sex and its base record's height (NAM6).
*/

// The race's attacks, or when it lists none, those of the race its ATKR
// names (empty when neither has any). Their attack types are global ids.
std::vector<espm::RACE::Data::Attack> RaceAttacks(WorldState& worldState,
                                                  uint32_t raceId);

// The attack hit names among its aggressor's race's (case ignored), when the
// attack is a bash and a power attack exactly when the hit says so; nullopt
// when the hit names none, names one the race does not have or one that
// disagrees with it, and for a bow or crossbow shot.
std::optional<espm::RACE::Data::Attack> AttackOf(const MpActor& aggressor,
                                                 const HitData& hit);

// Whether the attack swings the hand (0 left, 1 right, as
// MpActor::GetEquippedWeapon; upstream skymp #1151): an attack with the
// race's Left flag the left, a dual attack (attackStartDualWield,
// attackPowerStartDualWield, the playable races' only two, neither flagged)
// both, any other the right.
bool AttackSwingsHand(const espm::RACE::Data::Attack& attack, size_t hand);

// Whether hit is an arrow or a bolt: its source a bow or crossbow and not a
// bash with it.
bool IsBowOrCrossbowShot(WorldState& worldState, const HitData& hit);

// THORNSWOOD (Thornswood #8582). The ammunition worn for a bow or crossbow
// shot: its arrow or bolt record, or none for any other hit.
espm::LookupResult ShotAmmo(const MpActor& aggressor, const HitData& hit);

// The reference's own scale (XSCL): 1 for an actor the server made (a
// person, a spawned NPC). The game multiplies a blow by it.
float ReferenceScale(const MpActor& actor);

// What an actor pays of a spell's cost, a stream's cost for a second, or the
// charge a staff's cast takes: less by its skill in the effect's school and by
// what it wears that makes that school cheaper. 1 for an effect of no school.
float CastCostMult(const MpActor& caster, espm::ActorValue school);

// The game's GetScale: the reference's scale times its race's height for its
// sex times its base record's height. The game multiplies reach by it.
float Scale(const MpActor& actor);

// Whether the actor is female: its appearance's, when it has one (a person),
// otherwise its base record's (ACBS), through its templates.
bool IsFemale(const MpActor& actor);

// THORNSWOOD (Thornswood #8986). The behaviour graph its race names for its
// sex (RACE NAM3), the male one when the race names no female one; empty
// when the race names none.
std::string BehaviorGraph(const MpActor& actor);

}
