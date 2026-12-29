#include "Explosions.h"

#include "MpActor.h"
#include "MpObjectReference.h"
#include "SpSnippet.h"
#include "WorldState.h"
#include "libespm/ObjectBounds.h"
#include "libespm/espm.h"
#include "script_objects/EspmGameObject.h"
#include <algorithm>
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

// The magic effects of the explosion's enchantment (the fire of a falling
// oil lamp), as global form ids.
std::vector<uint32_t> EnchantmentEffects(WorldState& worldState,
                                         const espm::LookupResult& explosion,
                                         const espm::EXPL::Data& data)
{
  std::vector<uint32_t> res;
  if (!data.enchantment) {
    return res;
  }
  const auto enchantment = worldState.GetEspm().GetBrowser().LookupById(
    explosion.ToGlobalId(data.enchantment));
  if (!enchantment.rec || enchantment.rec->GetType() != espm::ENCH::kType) {
    return res;
  }
  for (const auto& effect :
       enchantment.GetGlobalEffects(worldState.GetEspmCache())) {
    if (effect.effectId) {
      res.push_back(effect.effectId);
    }
  }
  return res;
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

void Explosions::Show(MpObjectReference& at, uint32_t explosionId)
{
  if (at.GetParent()) {
    TellClients(at, explosionId);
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
  spdlog::trace("Explosions::Detonate {:x} - {} ({:x}) by {:x}: radius {}, "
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
    if (DistanceToModel(*worldState, *neighbour, origin) <= radius) {
      reached.push_back(neighbour->GetFormId());
    }
  }

  const float healthDamage = HealthDamage(*worldState, explosion, data);
  const auto effects = EnchantmentEffects(*worldState, explosion, data);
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
    // Its enchantment's effects reach the reference as well: an oil pool
    // catches fire from a falling lamp's by its fire keyword.
    for (uint32_t effectId : effects) {
      if (worldState->LookupFormById(targetId).get() != target ||
          target->IsDisabled()) {
        break;
      }
      VarValue effectArgs[2] = {
        args[0], // akCaster
        VarValue(std::make_shared<EspmGameObject>(
          worldState->GetEspm().GetBrowser().LookupById(effectId))) // akEffect
      };
      target->SendPapyrusEvent("OnMagicEffectApply", effectArgs, 2);
    }
    if (worldState->LookupFormById(targetId).get() != target ||
        target->IsDisabled()) {
      continue;
    }

    if (auto* actor = target->AsActor()) {
      if (actor->IsCreatedAsPlayer() || actor->IsDead() ||
          !(healthDamage > 0.f) || (cause && !cause->CanHarm(*actor))) {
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

float Explosions::DistanceToModel(WorldState& worldState,
                                  MpObjectReference& target,
                                  const NiPoint3& point)
{
  const NiPoint3 offset = point - target.GetPos();
  const auto base =
    worldState.GetEspm().GetBrowser().LookupById(target.GetBaseId());
  const auto bounds =
    espm::GetObjectBounds(base.rec, worldState.GetEspmCache());
  if (!bounds) {
    return offset.Length();
  }
  constexpr float kDegreesToRadians = 3.14159265358979f / 180.f;
  const float heading = target.GetAngle().z * kDegreesToRadians;
  const float cosine = std::cos(heading);
  const float sine = std::sin(heading);
  // The reference's own axes: +y ahead (sin, cos), +x to its right.
  const float local[3] = { offset.x * cosine - offset.y * sine,
                           offset.x * sine + offset.y * cosine, offset.z };
  // The scale its record places it at; the server keeps no other.
  float scale = 1.f;
  const auto record =
    worldState.GetEspm().GetBrowser().LookupById(target.GetFormId());
  if (const auto refr = espm::Convert<espm::REFR>(record.rec)) {
    const float placed = refr->GetData(worldState.GetEspmCache()).scale;
    if (placed > 0.f && std::isfinite(placed)) {
      scale = placed;
    }
  }
  float squared = 0.f;
  for (int axis = 0; axis < 3; ++axis) {
    const float a = static_cast<float>(bounds->pos1[axis]) * scale;
    const float b = static_cast<float>(bounds->pos2[axis]) * scale;
    const float nearest =
      std::clamp(local[axis], std::min(a, b), std::max(a, b));
    const float gap = local[axis] - nearest;
    squared += gap * gap;
  }
  return std::sqrt(squared);
}

std::vector<uint32_t> Explosions::ActorsWithin(MpObjectReference& from,
                                               uint32_t areaFeet)
{
  constexpr float kUnitsPerFoot = 21.3333f;
  const float radius = static_cast<float>(areaFeet) * kUnitsPerFoot;
  auto worldState = from.GetParent();
  const auto pos = from.GetPos();
  std::vector<uint32_t> reached;
  for (const auto neighbour : worldState->GetNeighborsByPosition(
         from.GetCellOrWorld().ToFormId(worldState->espmFiles),
         static_cast<int16_t>(pos.x / 4096),
         static_cast<int16_t>(pos.y / 4096))) {
    const auto actor = neighbour ? neighbour->AsActor() : nullptr;
    if (actor && !actor->IsDisabled() &&
        actor->GetCellOrWorld() == from.GetCellOrWorld() &&
        DistanceToModel(*worldState, *actor, pos) <= radius) {
      reached.push_back(actor->GetFormId());
    }
  }
  return reached;
}
