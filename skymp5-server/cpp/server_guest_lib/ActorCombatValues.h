#pragma once
#include "libespm/ActorValue.h"
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

class MpActor;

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

}
