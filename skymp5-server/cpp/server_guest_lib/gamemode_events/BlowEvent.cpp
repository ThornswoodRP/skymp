#include "BlowEvent.h"

#include "MpActor.h"
#include <cmath>
#include <nlohmann/json.hpp>

BlowEvent::BlowEvent(const MpActor& target_, const MpActor& aggressor_,
                     uint32_t source_, float damage_, float stopped_,
                     float health_, const Kind& kind_)
  : targetId(target_.GetFormId())
  , aggressorId(aggressor_.GetFormId())
  , source(source_)
  , damage(damage_)
  , stopped(stopped_)
  , health(health_)
  , stamina(aggressor_.GetStaminaAtSwing())
  , kind(kind_)
{
}

const char* BlowEvent::GetName() const
{
  return "onBlow";
}

std::string BlowEvent::GetArgumentsJsonArray() const
{
  return nlohmann::json::array({ targetId,
                                 aggressorId,
                                 source,
                                 { { "damage", damage },
                                   { "stopped", stopped },
                                   { "health", health },
                                   { "stamina", stamina },
                                   { "power", kind.power },
                                   { "bash", kind.bash },
                                   { "sneak", kind.sneak },
                                   { "blocked", kind.blocked },
                                   { "perfect", kind.perfect },
                                   { "spell", kind.spell },
                                   { "gallop", kind.gallop } } })
    .dump();
}

uint32_t BlowEvent::GetTargetId() const noexcept
{
  return targetId;
}

float BlowEvent::GetDamage() const noexcept
{
  return damage;
}

bool BlowEvent::SetDamage(float damage_)
{
  if (!std::isfinite(damage_) || damage_ < 0.f) {
    return false;
  }
  damage = damage_;
  return true;
}
