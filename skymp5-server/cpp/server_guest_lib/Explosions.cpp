#include "Explosions.h"

#include "MpActor.h"
#include "MpObjectReference.h"
#include "SpSnippet.h"
#include "WorldState.h"
#include "libespm/espm.h"
#include "script_objects/EspmGameObject.h"
#include <array>
#include <cmath>
#include <spdlog/spdlog.h>
#include <vector>

// The helpers are in the module's own namespace: the server compiles its
// sources eight to a file (cmake/thornswood_unity_build.cmake).
namespace Explosions {
namespace {

// The health an NPC loses to the explosion: its own damage, then each
// harmful effect of its enchantment on health (the fire of burning oil), as
// the server counts a damaging spell's (TES5DamageFormula).
float HealthDamage(WorldState& worldState, const espm::LookupResult& explosion,
                   const espm::EXPL::Data& data)
{
  float damage = std::isfinite(data.damage) ? data.damage : 0.f;
  if (!data.enchantment) {
    return damage;
  }
  const auto enchantment = worldState.GetEspm().GetBrowser().LookupById(
    explosion.ToGlobalId(data.enchantment));
  if (!enchantment.rec || enchantment.rec->GetType() != espm::ENCH::kType) {
    return damage;
  }
  for (const auto& effect :
       enchantment.GetGlobalEffects(worldState.GetEspmCache())) {
    if (!effect.effectId || !std::isfinite(effect.magnitude)) {
      continue;
    }
    const auto magicEffect =
      espm::GetData<espm::MGEF>(effect.effectId, &worldState).data;
    const bool harmful = magicEffect.IsFlagSet(espm::MGEF::Flags::Hostile) ||
      magicEffect.IsFlagSet(espm::MGEF::Flags::Detrimental);
    if (harmful && magicEffect.primaryAV == espm::ActorValue::Health) {
      damage += effect.magnitude;
    }
  }
  return damage > 0.f ? damage : 0.f;
}

// Each client near the reference sets the explosion off in its own game.
void TellClients(MpObjectReference& at, uint32_t explosionId)
{
  auto worldState = at.GetParent();
  const std::vector<std::optional<
    std::variant<bool, double, std::string, SpSnippetObjectArgument>>>
    args = { SpSnippetObjectArgument{
               SpSnippet::MakeLongFormId(worldState, explosionId), "Form" },
             1.0, false, false };
  // Executing a snippet only queues a message, so the listeners cannot
  // change under the loop; a copy keeps it so if that ever changes.
  const auto listeners = at.GetActorListeners();
  for (MpActor* listener : listeners) {
    SpSnippet("ObjectReference", "PlaceAtMe", args, at.GetFormId())
      .Execute(listener, SpSnippetMode::kNoReturnResult);
  }
}

}
}

size_t Explosions::Detonate(MpObjectReference& at, uint32_t explosionId,
                            uint32_t causeActorId, bool tellClients)
{
  auto worldState = at.GetParent();
  if (!worldState || !worldState->HasEspm() || !explosionId) {
    return 0;
  }
  const auto explosion =
    worldState->GetEspm().GetBrowser().LookupById(explosionId);
  const auto expl = espm::Convert<espm::EXPL>(explosion.rec);
  if (!expl) {
    spdlog::warn("Explosions::Detonate {:x} - {:x} is not an explosion",
                 at.GetFormId(), explosionId);
    return 0;
  }
  const auto data = expl->GetData(worldState->GetEspmCache());

  // The reference and the actor that set it off are held for the whole
  // explosion: the OnHit events below run scripts, which may delete either.
  const auto atForm = worldState->LookupFormById(at.GetFormId());
  if (atForm.get() != &at) {
    return 0;
  }
  const auto causeForm = causeActorId
    ? worldState->LookupFormById(causeActorId)
    : std::shared_ptr<MpForm>();
  MpActor* cause = causeForm ? causeForm->AsActor() : nullptr;

  if (tellClients) {
    TellClients(at, explosionId);
  }

  const float radius = std::isfinite(data.radius) ? data.radius : 0.f;
  spdlog::info("Explosions::Detonate {:x} - {} ({:x}) by {:x}: radius {}, "
               "damage {}",
               at.GetFormId(), data.editorId, explosionId, causeActorId,
               radius, data.damage);
  if (radius <= 0.f) {
    return 0;
  }

  // The references near it are gathered first: looking them up may load
  // the cells around, and scripts woken below may add or remove references.
  const NiPoint3 origin = at.GetPos();
  const uint32_t cellOrWorld =
    at.GetCellOrWorld().ToFormId(worldState->espmFiles);
  std::vector<uint32_t> reached;
  for (MpObjectReference* neighbour : worldState->GetNeighborsByPosition(
         cellOrWorld, static_cast<int16_t>(origin.x / 4096),
         static_cast<int16_t>(origin.y / 4096))) {
    if (!neighbour || neighbour == &at || neighbour->IsDisabled() ||
        neighbour->GetCellOrWorld() != at.GetCellOrWorld()) {
      continue;
    }
    if ((neighbour->GetPos() - origin).SqrLength() <= radius * radius) {
      reached.push_back(neighbour->GetFormId());
    }
  }

  const float healthDamage = HealthDamage(*worldState, explosion, data);
  size_t count = 0;
  for (uint32_t targetId : reached) {
    const auto targetForm = worldState->LookupFormById(targetId);
    auto* target = targetForm ? targetForm->AsObjectReference() : nullptr;
    if (!target || target->IsDisabled()) {
      continue;
    }
    ++count;

    // As the game's OnHit for an explosion: the source is the explosion.
    std::array<VarValue, 7> args;
    args[0] = cause ? VarValue(cause->ToGameObject())
                    : VarValue(at.ToGameObject()); // akAggressor
    args[1] =
      VarValue(std::make_shared<EspmGameObject>(explosion)); // akSource
    args[2] = VarValue::None();                              // akProjectile
    args[3] = VarValue(false);                               // abPowerAttack
    args[4] = VarValue(false);                               // abSneakAttack
    args[5] = VarValue(false);                               // abBashAttack
    args[6] = VarValue(false);                               // abHitBlocked
    target->SendPapyrusEvent("OnHit", args.data(), args.size());
    if (worldState->LookupFormById(targetId).get() != target ||
        target->IsDisabled()) {
      continue;
    }

    if (auto* actor = target->AsActor()) {
      if (actor->IsCreatedAsPlayer() || actor->IsDead() ||
          !(healthDamage > 0.f)) {
        continue;
      }
      auto values = actor->GetChangeForm().actorValues;
      const float maximum = actor->GetMaximumValues().health;
      if (!(maximum > 0.f)) {
        continue;
      }
      values.healthPercentage =
        std::max(0.f, values.healthPercentage - healthDamage / maximum);
      actor->NetSetPercentages(
        values, cause, std::vector<espm::ActorValue>{ espm::ActorValue::Health });
      continue;
    }

    if (data.damage > 0.f && std::isfinite(data.damage)) {
      target->SetActorCause(causeActorId);
      target->DamageObject(data.damage, Destruction::DamageKind::External);
    }
  }
  return count;
}
