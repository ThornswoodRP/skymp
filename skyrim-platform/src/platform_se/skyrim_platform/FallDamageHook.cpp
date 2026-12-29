#include "FallDamageHook.h"
#include "EventsApi.h"
#include "FallDamage.h"
#include "JsUtils.h"

namespace {
SKSE::Trampoline g_trampoline("Fall damage");
FallDamage::Queue g_falls;
using Damage = bool(RE::Actor*, float, RE::Actor*, bool);
Damage* g_damage = nullptr;

bool Apply(RE::Actor* actor, float amount, RE::Actor* attacker, bool flag)
{
  const bool player = actor && actor->GetFormID() == 0x14 &&
    actor == RE::PlayerCharacter::GetSingleton() && !actor->IsDead() &&
    std::isfinite(amount) && amount > 0;
  constexpr auto health = RE::ActorValue::kHealth;
  return g_falls.Apply(
    player,
    [&] {
      return actor->AsActorValueOwner()->GetPermanentActorValue(health) +
        actor->GetActorValueModifier(RE::ACTOR_VALUE_MODIFIER::kTemporary,
                                     health);
    },
    [&] { return actor->AsActorValueOwner()->GetActorValue(health); },
    [&] { return actor->IsDead(); },
    [&] { return g_damage(actor, amount, attacker, flag); });
}
}

void FallDamageHook::Install()
{
  if (g_damage) {
    return;
  }
  if (REL::Module::get().version() != REL::Version(1, 6, 1170, 0)) {
    logger::error("fall damage: unsupported runtime, no hooks installed");
    return;
  }
  const auto move =
    REL::ID(FallDamage::kMoveFinish).address() + FallDamage::kMoveOffset;
  const auto ragdoll =
    REL::ID(FallDamage::kRagdoll).address() + FallDamage::kRagdollOffset;
  const auto target = REL::ID(FallDamage::kDamage).address();
  if (!FallDamage::Matches(reinterpret_cast<const std::uint8_t*>(move), move,
                           reinterpret_cast<const std::uint8_t*>(ragdoll),
                           ragdoll, target)) {
    logger::error("fall damage: unexpected landing sites, no hooks installed");
    return;
  }
  g_trampoline.create(64);
  g_damage = reinterpret_cast<Damage*>(target);
  g_trampoline.write_call<5>(move, &Apply);
  g_trampoline.write_branch<5>(ragdoll, &Apply);
  logger::info("fall damage: watching move-finish and ragdoll landings");
}

void FallDamageHook::Clear()
{
  g_falls.Clear();
}

void FallDamageHook::Send(Napi::Env env)
{
  g_falls.Send([env](const FallDamage::Loss& loss) {
    auto obj = Napi::Object::New(env);
    AddObjProperty(&obj, "before", loss.before);
    AddObjProperty(&obj, "after", loss.after);
    AddObjProperty(&obj, "maximum", loss.maximum);
    EventsApi::SendEvent("fallDamage", { obj });
  });
}
