#pragma once

#include "IDamageFormula.h"
#include "libespm/ActorValue.h"

#include <cstdint>
#include <functional>

class WorldState;
namespace espm {
struct LookupResult;
}

// Implements vanilla Skyrim damage formula.
// Some parts may be missing. If they are, there should be a TODO regarding it.
// If there's no corresponding TODO, consider adding it and/or filing an issue.

class TES5DamageFormula : public IDamageFormula
{
public:
  // THORNSWOOD (Thornswood #9089). A critical hit's roll: a whole number
  // from 0 to 999.
  using CriticalRoll = std::function<uint32_t()>;

  // Whoever makes the formula names its roll: the server's is
  // RandomCriticalRoll, and a unit test's is one it can count on.
  explicit TES5DamageFormula(CriticalRoll criticalRoll);

  static CriticalRoll RandomCriticalRoll();

  [[nodiscard]] float CalculateDamage(const MpActor& aggressor,
                                      const MpActor& target,
                                      const HitData& hitData) const override;

  [[nodiscard]] BlowDamage CalculateBlow(
    const MpActor& aggressor, const MpActor& target,
    const HitData& hitData) const override;

  [[nodiscard]] float CalculateDamage(
    const MpActor& aggressor, const MpActor& target,
    const SpellCastData& spellCastData) const override;

  // THORNSWOOD (the Server Mechanics package's spell damage panel). A
  // spell's base damage before perks, resistances and any override: the sum
  // of its harmful health effects, a fire-and-forget spell's times their
  // duration. 0 for a spell that does no damage.
  static float GetBaseSpellDamage(WorldState& worldState,
                                  const espm::LookupResult& spell);

  // The share of a harmful effect the target's magic resistance and the
  // value that resists the effect let through.
  static float ResistanceMult(const MpActor& target,
                              espm::ActorValue resistValue);
  // The same for a poison, which magic resistance does nothing against.
  static float ValueResistanceMult(const MpActor& target,
                                   espm::ActorValue resistValue);

  // THORNSWOOD (Thornswood #10528). The damage one effect of a weapon's
  // enchantment does to the target's health, worked out as a spell's: 0 for
  // an effect that takes none.
  static float EffectDamage(const MpActor& aggressor, const MpActor& target,
                            uint32_t effectId, float magnitude,
                            uint32_t duration);

private:
  CriticalRoll criticalRoll;
};
