#include "ValueModifierEffectHook.h"
#include "ConsumedValueEffects.h"

/*
  THORNSWOOD PATCH (Thornswood #8410). ValueModifierEffect's virtual 0x20 is
  ModifyActorValue, through which a Value Modifier effect changes its value:
  at its start, every frame of its duration, and at its end for one with the
  Recover flag. Hooked on ValueModifierEffect's own vtable only, so the
  effect classes built on it (Peak Value Modifier, Accumulate Magnitude,
  Dual Value Modifier, Absorb) keep the game's own.
*/
namespace {
namespace C = ConsumedValueEffects;

void ModifyActorValue(RE::ValueModifierEffect* self, RE::Actor* actor,
                      float value, RE::ActorValue actorValue);
decltype(&ModifyActorValue) _ModifyActorValue = nullptr;

C::Source SourceOf(const RE::MagicItem* item)
{
  if (!item) {
    return C::Source::Other;
  }
  switch (item->GetFormType()) {
    case RE::FormType::AlchemyItem:
      return C::Source::Potion;
    case RE::FormType::Ingredient:
      return C::Source::Ingredient;
    default:
      return C::Source::Other;
  }
}

C::Value ValueOf(RE::ActorValue actorValue)
{
  switch (actorValue) {
    case RE::ActorValue::kHealth:
      return C::Value::Health;
    case RE::ActorValue::kStamina:
      return C::Value::Stamina;
    case RE::ActorValue::kMagicka:
      return C::Value::Magicka;
    default:
      return C::Value::Other;
  }
}

void ModifyActorValue(RE::ValueModifierEffect* self, RE::Actor* actor,
                      float value, RE::ActorValue actorValue)
{
  const auto* player = RE::PlayerCharacter::GetSingleton();
  if (self && player) {
    const auto caster = self->caster.get();
    if (C::LeftToServer(actor == player, caster.get() == player,
                        SourceOf(self->spell), ValueOf(actorValue))) {
      return;
    }
  }
  _ModifyActorValue(self, actor, value, actorValue);
}
}

void ValueModifierEffectHook::Install()
{
  REL::Relocation<std::uintptr_t> vtbl{ RE::VTABLE_ValueModifierEffect[0] };
  _ModifyActorValue = reinterpret_cast<decltype(_ModifyActorValue)>(
    vtbl.write_vfunc(0x20, ModifyActorValue));
  logger::info("ValueModifierEffect hooked so what the person drinks or eats "
               "changes their health, stamina and magicka on the server only");
}
