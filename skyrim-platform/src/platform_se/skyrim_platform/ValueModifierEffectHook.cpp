#include "ValueModifierEffectHook.h"
#include "ConsumedValueEffects.h"

/*
  THORNSWOOD PATCH (Thornswood #8410). ValueModifierEffect's virtual 0x20 is
  ModifyActorValue, through which a Value Modifier effect changes its value:
  at its start, every frame of its duration, and at its end for one with the
  Recover flag. Hooked on ValueModifierEffect's own vtable and, for a weapon's
  enchantment (Thornswood #10528), on AbsorbEffect's and on
  DualValueModifierEffect's (frost and shock), so the other effect classes
  built on it (Peak Value Modifier, Accumulate Magnitude) keep the game's own.
*/
namespace {
namespace C = ConsumedValueEffects;

void ModifyActorValue(RE::ValueModifierEffect* self, RE::Actor* actor,
                      float value, RE::ActorValue actorValue);
void ModifyAbsorbed(RE::ValueModifierEffect* self, RE::Actor* actor,
                    float value, RE::ActorValue actorValue);
void ModifyBoth(RE::ValueModifierEffect* self, RE::Actor* actor, float value,
                RE::ActorValue actorValue);
decltype(&ModifyActorValue) _ModifyActorValue = nullptr;
decltype(&ModifyActorValue) _ModifyAbsorbed = nullptr;
decltype(&ModifyActorValue) _ModifyBoth = nullptr;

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
    case RE::FormType::Enchantment:
      return item->GetDelivery() == RE::MagicSystem::Delivery::kTouch &&
          item->GetCastingType() ==
            RE::MagicSystem::CastingType::kFireAndForget
        ? C::Source::Weapon
        : C::Source::Other;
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

bool LeftToServer(const RE::ValueModifierEffect* self, const RE::Actor* actor,
                  RE::ActorValue actorValue)
{
  const auto* player = RE::PlayerCharacter::GetSingleton();
  if (self && player) {
    const auto caster = self->caster.get();
    return C::LeftToServer(actor == player, caster.get() == player,
                           SourceOf(self->spell), ValueOf(actorValue));
  }
  return false;
}

void ModifyActorValue(RE::ValueModifierEffect* self, RE::Actor* actor,
                      float value, RE::ActorValue actorValue)
{
  if (!LeftToServer(self, actor, actorValue)) {
    _ModifyActorValue(self, actor, value, actorValue);
  }
}

void ModifyAbsorbed(RE::ValueModifierEffect* self, RE::Actor* actor,
                    float value, RE::ActorValue actorValue)
{
  if (!LeftToServer(self, actor, actorValue)) {
    _ModifyAbsorbed(self, actor, value, actorValue);
  }
}

// Called with the primary value, and changes the second one itself.
void ModifyBoth(RE::ValueModifierEffect* self, RE::Actor* actor, float value,
                RE::ActorValue actorValue)
{
  if (!LeftToServer(self, actor, actorValue)) {
    _ModifyBoth(self, actor, value, actorValue);
  }
}
}

void ValueModifierEffectHook::Install()
{
  REL::Relocation<std::uintptr_t> vtbl{ RE::VTABLE_ValueModifierEffect[0] };
  _ModifyActorValue = reinterpret_cast<decltype(_ModifyActorValue)>(
    vtbl.write_vfunc(0x20, ModifyActorValue));
  REL::Relocation<std::uintptr_t> absorb{ RE::VTABLE_AbsorbEffect[0] };
  _ModifyAbsorbed = reinterpret_cast<decltype(_ModifyAbsorbed)>(
    absorb.write_vfunc(0x20, ModifyAbsorbed));
  REL::Relocation<std::uintptr_t> both{
    RE::VTABLE_DualValueModifierEffect[0]
  };
  _ModifyBoth = reinterpret_cast<decltype(_ModifyBoth)>(
    both.write_vfunc(0x20, ModifyBoth));
  logger::info("ValueModifierEffect hooked so what the person drinks or eats, "
               "and what a weapon's enchantment does, changes their health, "
               "stamina and magicka on the server only");
}
