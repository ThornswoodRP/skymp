#include "GetBaseActorValues.h"
#include "EvaluateTemplate.h"
#include "WorldState.h"
#include <algorithm>
#include <spdlog/spdlog.h>

void BaseActorValues::VisitBaseActorValuesAndPercentages(
  BaseActorValues& baseActorValues, MpChangeForm& changeForm,
  CreateActorMessage& message)
{
  message.props.health = baseActorValues.health;
  message.props.stamina = baseActorValues.stamina;
  message.props.magicka = baseActorValues.magicka;
  message.props.healRate = baseActorValues.healRate;
  message.props.staminaRate = baseActorValues.staminaRate;
  message.props.magickaRate = baseActorValues.magickaRate;
  message.props.healRateMult = baseActorValues.healRateMult;
  message.props.staminaRateMult = baseActorValues.staminaRateMult;
  message.props.magickaRateMult = baseActorValues.magickaRateMult;
  message.props.healthPercentage = changeForm.actorValues.healthPercentage;
  message.props.staminaPercentage = changeForm.actorValues.staminaPercentage;
  message.props.magickaPercentage = changeForm.actorValues.magickaPercentage;
}

// TODO: implement auto-calc flag
BaseActorValues GetBaseActorValues(WorldState* worldState, uint32_t baseId,
                                   uint32_t raceIdOverride,
                                   const std::vector<FormDesc>& templateChain,
                                   bool applyPlayerOverrides)
{

  auto npcData = espm::GetData<espm::NPC_>(baseId, worldState);

  uint32_t raceId = raceIdOverride
    ? raceIdOverride
    : EvaluateTemplate<espm::NPC_::UseTraits>(
        worldState, baseId, templateChain,
        [](const auto& npcLookupResult, const auto& npcData) {
          return npcLookupResult.ToGlobalId(npcData.race);
        });
  auto raceData = espm::GetData<espm::RACE>(raceId, worldState);

  espm::NPC_::Data attributesNpcData = EvaluateTemplate<espm::NPC_::UseStats>(
    worldState, baseId, templateChain,
    [](const auto&, const auto& npcData) { return npcData; });

  BaseActorValues actorValues;

  // THORNSWOOD (Thornswood #10756). An animal's record takes more off than its
  // race starts with: a chicken's race has 0 magicka and its record takes 25
  // away. Those came out as 100, so chickens, hares and goats had a person's
  // magicka and a farm goat a person's health. What is left when the race and
  // the record's offset leave nothing is what the Creation Kit worked out for
  // the record, its class and level counted; below 0 is none.
  const auto& npc = attributesNpcData;
  const auto value = [&](float starting, int16_t offset, int16_t workedOut) {
    const float sum = starting + offset;
    if (sum > 0 || !npc.hasWorkedOutValues) {
      return std::max(sum, 0.f);
    }
    return std::max(static_cast<float>(workedOut), 0.f);
  };
  actorValues.health =
    value(raceData.startingHealth, npc.healthOffset, npc.workedOutHealth);
  actorValues.magicka =
    value(raceData.startingMagicka, npc.magickaOffset, npc.workedOutMagicka);
  actorValues.stamina =
    value(raceData.startingStamina, npc.staminaOffset, npc.workedOutStamina);

  if (actorValues.health <= 0) { // no magicka or stamina is ok, no health isn't
    spdlog::warn("GetBaseActorValues {:x} {:x} - the record gives no health: "
                 "startingHealth={}, healthOffset={}, defaulting to 100",
                 baseId, raceIdOverride, raceData.startingHealth,
                 npc.healthOffset);
    actorValues.health = 100.f;
  }

  actorValues.healRate = raceData.healRegen;
  actorValues.magickaRate = raceData.magickaRegen;
  actorValues.staminaRate = raceData.staminaRegen;

  spdlog::trace(
    "GetBaseActorValues {:x} {:x} - startingHealth={}, healthOffset={}",
    baseId, raceIdOverride, raceData.startingHealth,
    attributesNpcData.healthOffset);

  if (baseId == 0x7 && applyPlayerOverrides) {
    for (const auto& [av, value] : worldState->PlayerBaseFieldsFor(raceId)) {
      switch (av) {
        case espm::ActorValue::Health: actorValues.health = value; break;
        case espm::ActorValue::Stamina: actorValues.stamina = value; break;
        case espm::ActorValue::Magicka: actorValues.magicka = value; break;
        case espm::ActorValue::HealRate: actorValues.healRate = value; break;
        case espm::ActorValue::StaminaRate: actorValues.staminaRate = value; break;
        case espm::ActorValue::MagickaRate: actorValues.magickaRate = value; break;
        default: break; // ReplacePlayerBaseOverrides validates the field set.
      }
    }
  }

  return actorValues;
}
