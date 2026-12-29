#pragma once
#include "HitData.h"
#include "SpellCastData.h"

class MpActor;

// THORNSWOOD (Thornswood #10527). What a weapon's blow comes to: the damage
// that lands, and the damage the target's block kept off it. Both come from
// one roll of the blow, so a critical counts in both or in neither.
struct BlowDamage
{
  float landed = 0.f;
  float stopped = 0.f;

  void Scale(float mult)
  {
    landed *= mult;
    stopped *= mult;
  }
};

class IDamageFormula
{
public:
  virtual ~IDamageFormula() = default;

  [[nodiscard]] virtual float CalculateDamage(
    const MpActor& aggressor, const MpActor& target,
    const HitData& hitData) const = 0;

  // CalculateDamage of the same blow is this one's landed. A formula that
  // knows no block stops nothing.
  [[nodiscard]] virtual BlowDamage CalculateBlow(const MpActor& aggressor,
                                                 const MpActor& target,
                                                 const HitData& hitData) const
  {
    return { CalculateDamage(aggressor, target, hitData), 0.f };
  }

  [[nodiscard]] virtual float CalculateDamage(
    const MpActor& aggressor, const MpActor& target,
    const SpellCastData& spellCastData) const = 0;
};
