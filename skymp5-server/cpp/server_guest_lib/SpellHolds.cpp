#include "SpellHolds.h"

#include "MpActor.h"
#include "WorldState.h"
#include "gamemode_events/SpellHoldEvent.h"

namespace SpellHolds {

const char* NameOf(Kind kind)
{
  switch (kind) {
    case Kind::Frozen:
      return "frozen";
    case Kind::Calm:
      return "calm";
    case Kind::Fear:
      return "fear";
    case Kind::Frenzy:
      return "frenzy";
    case Kind::Rally:
      return "rally";
    case Kind::Invisible:
      return "invisible";
  }
  return "";
}

bool IsForEnemiesToo(Kind kind)
{
  return kind != Kind::Invisible;
}

std::optional<Kind> KindNamed(std::string_view name)
{
  for (size_t i = 0; i < kKinds; ++i) {
    if (name == NameOf(static_cast<Kind>(i))) {
      return static_cast<Kind>(i);
    }
  }
  return std::nullopt;
}

std::optional<Kind> KindOf(const espm::MGEF::DATA& effect)
{
  using EffectType = espm::MGEF::EffectType;
  switch (effect.effectType) {
    case EffectType::Paralysis:
      return Kind::Frozen;
    case EffectType::Calm:
      return Kind::Calm;
    case EffectType::Demoralize:
    case EffectType::TurnUndead:
      return Kind::Fear;
    case EffectType::Frenzy:
      return Kind::Frenzy;
    case EffectType::Rally:
      return Kind::Rally;
    case EffectType::Invisibility:
      return Kind::Invisible;
    default:
      return std::nullopt;
  }
}

bool Land(MpActor& causer, MpActor& target, Kind kind, float seconds,
          uint32_t sourceId)
{
  // Fury gives courage beside its frenzy. A frenzied one runs from nobody as
  // it is, and one made to fear later should.
  if (target.IsDead() ||
      (kind == Kind::Fear && target.GetSpellHold(Kind::Rally)) ||
      (kind == Kind::Rally && target.GetSpellHold(Kind::Frenzy))) {
    return false;
  }
  auto& world = *target.GetParent();
  // Held: whoever listens may take the target out of the world.
  const auto targetForm = world.LookupFormById(target.GetFormId());
  const auto life = target.GetRuntimeLifeIdentity();
  const auto causerId = causer.GetFormId();

  SpellHoldEvent event(target.GetFormId(), causerId, kind, seconds, sourceId);
  event.Fire(&world);

  if (target.GetRuntimeLifeIdentity() != life ||
      world.LookupFormById(target.GetFormId()) != targetForm ||
      event.GetSeconds() <= 0.f) {
    return false;
  }
  target.HoldBySpell(kind, causerId,
                     std::chrono::milliseconds(
                       static_cast<int64_t>(event.GetSeconds() * 1000.f)));
  return true;
}

}
