#include "PapyrusActor.h"

#include "ActiveEffects.h"
#include "ActorCombatValues.h"
#include "ConditionsEvaluator.h"
#include "condition_functions/GetEquippedItemType.h"
#include "MagicEffectScripts.h"
#include "MpActor.h"
#include "PapyrusFormList.h"
#include "PapyrusObjectReference.h"
#include "PerkEntryPoints.h"
#include "ScriptedCast.h"
#include "SoulTrap.h"
#include "SpSnippetFunctionGen.h"
#include "script_objects/EspmGameObject.h"
#include "script_objects/MpFormGameObject.h"

#include "EvaluateTemplate.h"
#include "papyrus-vm/CIString.h"
#include <algorithm>
#include <utility>

namespace {
espm::ActorValue ConvertToAV(CIString actorValueName)
{
  if (!actorValueName.compare("health")) {
    return espm::ActorValue::Health;
  }
  if (!actorValueName.compare("stamina")) {
    return espm::ActorValue::Stamina;
  }
  if (!actorValueName.compare("magicka")) {
    return espm::ActorValue::Magicka;
  }
  return espm::ActorValue::None;
}

// THORNSWOOD (Thornswood #9919). A blow a script deals. A death by it is put
// down to killer, and is asked about like any other (MpActor::AskBeforeDeath,
// the gamemode's onDying). One magic effect is one blow: Destroy Living
// damages past all health and then calls Kill, and somebody whose death was
// refused at the first is not asked for again at the second.
template <class Fn>
void DealBlow(MpActor& target, ActiveMagicEffectGameObject* effect, Fn&& blow)
{
  if (target.IsDead() || (effect && effect->WasDeathRefused())) {
    return;
  }
  const auto worldState = target.GetParent();
  const auto held = worldState->LookupFormById(target.GetFormId());
  blow();
  if (effect && worldState->LookupFormById(held->GetFormId()) == held &&
      !target.IsDead()) {
    effect->SetDeathRefused();
  }
}

// Thornswood #10588. The magic effect whose script this is, if it is one's.
std::shared_ptr<ActiveMagicEffectGameObject> RunningEffect(
  IPapyrusCompatibilityPolicy* policy, const VarValue& self)
{
  return policy && self.HasMetaStackId()
    ? policy->FindRunningEffect(self.GetMetaStackId())
    : nullptr;
}

// An effect's script holds an actor for as long as the effect lasts.
void HoldByEffect(MpActor& actor, ActiveMagicEffectGameObject& effect,
                  SpellHolds::Kind kind)
{
  if (!effect.AsksToHold(kind)) {
    return;
  }
  const auto form =
    actor.GetParent()->LookupFormByIdNoLoad(effect.GetCasterId());
  const auto caster = form ? form->AsActor() : nullptr;
  SpellHolds::Land(caster ? *caster : actor, actor, kind, effect.GetDuration(),
                   effect.GetSpellId(), effect.GetBaseEffectId());
}

void EndHoldOfEffect(MpActor& actor, const ActiveMagicEffectGameObject& effect,
                     SpellHolds::Kind kind)
{
  const auto hold = actor.GetSpellHold(kind);
  if (hold && hold->causerId == effect.GetCasterId() &&
      hold->effectId == effect.GetBaseEffectId()) {
    actor.EndSpellHold(kind);
  }
}

VarValue ItemOrNone(const MpActor& actor,
                    const std::optional<Inventory::Entry>& entry)
{
  if (!entry) {
    return VarValue::None();
  }
  return VarValue(std::make_shared<EspmGameObject>(
    actor.GetParent()->GetEspm().GetBrowser().LookupById(entry->baseId)));
}

// The value a script names, or None with a line in the log.
espm::ActorValue NamedValue(const char* function, const VarValue& name)
{
  const auto text = static_cast<const char*>(name);
  if (const auto av = ActorCombatValues::FromName(text ? text : "")) {
    return *av;
  }
  spdlog::error("Actor.{} - no actor value is named '{}'", function,
                text ? text : "");
  return espm::ActorValue::None;
}
}

VarValue PapyrusActor::DrawWeapon(VarValue self,
                                  const std::vector<VarValue>& arguments)
{
  // TODO: consider making this SpSnippetMode::kNoReturnResult
  return ExecuteSpSnippetAndGetPromise(GetName(), "DrawWeapon",
                                       compatibilityPolicy, self, arguments,
                                       true, SpSnippetMode::kReturnResult);
}

VarValue PapyrusActor::UnequipAll(VarValue self,
                                  const std::vector<VarValue>& arguments)
{
  // TODO: consider making this SpSnippetMode::kNoReturnResult
  return ExecuteSpSnippetAndGetPromise(GetName(), "UnequipAll",
                                       compatibilityPolicy, self, arguments,
                                       true, SpSnippetMode::kReturnResult);
}

VarValue PapyrusActor::PlayIdle(VarValue self,
                                const std::vector<VarValue>& arguments)
{
  // TODO: consider making this SpSnippetMode::kNoReturnResult
  return ExecuteSpSnippetAndGetPromise(GetName(), "PlayIdle",
                                       compatibilityPolicy, self, arguments,
                                       true, SpSnippetMode::kReturnResult);
}

VarValue PapyrusActor::GetSitState(VarValue self,
                                   const std::vector<VarValue>& arguments)
{
  // TODO: make this non-latent
  return ExecuteSpSnippetAndGetPromise(GetName(), "GetSitState",
                                       compatibilityPolicy, self, arguments,
                                       true, SpSnippetMode::kReturnResult);
}

VarValue PapyrusActor::IsWeaponDrawn(VarValue self,
                                     const std::vector<VarValue>& arguments)
{
  if (auto actor = GetFormPtr<MpActor>(self)) {
    return VarValue(actor->IsWeaponDrawn());
  }
  return VarValue(false);
}

VarValue PapyrusActor::RestoreActorValue(
  VarValue self, const std::vector<VarValue>& arguments)
{
  espm::ActorValue attributeName =
    ConvertToAV(static_cast<const char*>(arguments[0]));
  float modifier = static_cast<double>(arguments[1]);
  if (auto actor = GetFormPtr<MpActor>(self)) {
    actor->RestoreActorValue(attributeName, modifier);
  }
  return VarValue();
}

VarValue PapyrusActor::SetActorValue(VarValue self,
                                     const std::vector<VarValue>& arguments)
{
  if (auto actor = GetFormPtr<MpActor>(self)) {

    // TODO: fix that at least for important AVs like attributes
    // SpSnippet impl helps scripted draugrs attack, nothing more (Aggression
    // var)
    spdlog::warn("SetActorValue executes locally at this moment. Results will "
                 "not affect server calculations");

    auto it = actor->GetParent()->hosters.find(actor->GetFormId());

    auto serializedArgs =
      SpSnippetFunctionGen::SerializeArguments(arguments, actor->GetParent());

    // spsnippet don't support auto sending to host. so determining current
    // hoster explicitly
    SpSnippet(GetName(), "SetActorValue", serializedArgs, actor->GetFormId())
      .Execute(it == actor->GetParent()->hosters.end()
                 ? actor
                 : &actor->GetParent()->GetFormAt<MpActor>(it->second),
               SpSnippetMode::kNoReturnResult);
  }
  return VarValue();
}

VarValue PapyrusActor::DamageActorValue(VarValue self,
                                        const std::vector<VarValue>& arguments)
{
  espm::ActorValue attributeName =
    ConvertToAV(static_cast<const char*>(arguments[0]));
  float modifier = static_cast<double>(arguments[1]);
  if (auto actor = GetFormPtr<MpActor>(self)) {
    // Thornswood #9919. Whose doing it is: the one who cast the magic effect
    // whose script this is.
    const auto effect = compatibilityPolicy && self.HasMetaStackId()
      ? compatibilityPolicy->FindRunningEffect(self.GetMetaStackId())
      : nullptr;
    const auto casterForm = effect
      ? actor->GetParent()->LookupFormById(effect->GetCasterId())
      : nullptr;
    const auto caster = casterForm ? casterForm->AsActor() : nullptr;
    auto blow = [&] {
      actor->DamageActorValue(attributeName, modifier, caster);
    };
    const bool kills = attributeName == espm::ActorValue::Health &&
      std::abs(modifier) >= actor->GetChangeForm().actorValues.healthPercentage *
          actor->GetMaximumValues().health;
    if (kills) {
      DealBlow(*actor, effect.get(), blow);
    } else {
      blow();
    }
  }
  return VarValue();
}

VarValue PapyrusActor::IsEquipped(VarValue self,
                                  const std::vector<VarValue>& arguments)
{
  if (arguments.size() < 1) {
    throw std::runtime_error("Papyrus Actor IsEquipped: wrong argument count");
  }

  auto selfRefr = GetFormPtr<MpForm>(self);
  auto actor = GetFormPtr<MpActor>(self);
  auto form = GetRecordPtr(arguments[0]);

  if (!form.rec) {
    return VarValue(false);
  }

  std::vector<uint32_t> formIds;

  if (espm::Convert<espm::FLST>(form.rec)) {
    formIds = PapyrusFormList::GetForms(form, selfRefr->GetParent());
  } else {
    formIds.emplace_back(form.ToGlobalId(form.rec->GetId()));
  }

  auto equipment = actor->GetEquipment().inv;
  // Enum entries of equipment
  for (auto& entry : equipment.entries) {
    // Filter out non-worn (in current implementation it is possible)
    if (entry.GetWorn() == Inventory::Worn::Right ||
        entry.GetWorn() == Inventory::Worn::Left) {
      // Enum entries of form list
      for (const auto& formId : formIds) {
        // If one of equipment entries matches one of formlist entries, then
        // return true
        if (entry.baseId == formId) {
          return VarValue(true);
        }
      }
    }
  }

  return VarValue(false);
}

VarValue PapyrusActor::GetActorValuePercentage(
  VarValue self, const std::vector<VarValue>& arguments)
{
  if (arguments.size() < 1) {
    throw std::runtime_error(
      "Papyrus Actor.GetActorValuePercentage: wrong argument count");
  }

  if (auto actor = GetFormPtr<MpActor>(self)) {
    espm::ActorValue attrID =
      ConvertToAV(static_cast<const char*>(arguments[0]));

    auto form = actor->GetChangeForm();
    if (attrID == espm::ActorValue::Health) {
      return VarValue(form.actorValues.healthPercentage);
    } else if (attrID == espm::ActorValue::Stamina) {
      return VarValue(form.actorValues.staminaPercentage);
    } else if (attrID == espm::ActorValue::Magicka) {
      return VarValue(form.actorValues.magickaPercentage);
    } else {
      return VarValue(0.0f);
    }
  }
  return VarValue(0.0f);
}

VarValue PapyrusActor::SetAlpha(VarValue self,
                                const std::vector<VarValue>& arguments)
{
  if (auto selfRefr = GetFormPtr<MpActor>(self)) {
    if (arguments.size() < 1) {
      throw std::runtime_error("SetAlpha requires at least one argument");
    }
    // TODO: Make normal sync for this. For now using workaround to inform
    // neigbours by sending papyrus functions to them.
    auto funcName = "SetAlpha";
    auto serializedArgs = SpSnippetFunctionGen::SerializeArguments(
      arguments, selfRefr->GetParent());
    for (auto listener : selfRefr->GetActorListeners()) {
      SpSnippet(GetName(), funcName, serializedArgs, selfRefr->GetFormId())
        .Execute(listener, SpSnippetMode::kNoReturnResult);
    }
  }
  return VarValue::None();
}

namespace {
bool ValidateItemEquipability(const char* papyrusMethodName,
                              WorldState* worldState,
                              const espm::LookupResult& lookupRes)
{
  if (!lookupRes.rec) {
    spdlog::error("{} - invalid form", papyrusMethodName);
    return false;
  }

  if (!espm::utils::IsItem(lookupRes.rec->GetType())) {
    spdlog::error("{} - form is not an item", papyrusMethodName);
    return false;
  }

  if (espm::utils::Is<espm::LIGH>(lookupRes.rec->GetType())) {
    auto res = espm::Convert<espm::LIGH>(lookupRes.rec)
                 ->GetData(worldState->GetEspmCache());
    bool isTorch = res.data.flags & espm::LIGH::Flags::CanBeCarried;
    if (!isTorch) {
      spdlog::error("{} - form is LIGH without CanBeCarried flag",
                    papyrusMethodName);
      return false;
    }
  }

  return true;
}

void AddItemIfNotPresent(MpActor* actor, const espm::LookupResult& lookupRes)
{
  // If no such item in inventory, add one (this is standard behavior)
  auto baseId = lookupRes.ToGlobalId(lookupRes.rec->GetId());
  if (actor->GetInventory().GetItemCount(baseId) == 0) {
    actor->AddItem(baseId, 1);
  }
}
}

VarValue PapyrusActor::EquipItem(VarValue self,
                                 const std::vector<VarValue>& arguments)
{
  if (auto actor = GetFormPtr<MpActor>(self)) {
    auto worldState = actor->GetParent();
    if (!worldState) {
      spdlog::error("EquipItem - no WorldState attached");
      return VarValue::None();
    }

    if (arguments.size() < 1) {
      spdlog::error("EquipItem - invalid argument count");
      return VarValue::None();
    }

    auto lookupRes = GetRecordPtr(arguments[0]);

    if (!ValidateItemEquipability("EquipItem", worldState, lookupRes)) {
      return VarValue::None();
    }

    AddItemIfNotPresent(actor, lookupRes);

    SpSnippet(
      GetName(), "EquipItem",
      SpSnippetFunctionGen::SerializeArguments(arguments, actor->GetParent()),
      actor->GetFormId())
      .Execute(actor, SpSnippetMode::kNoReturnResult);
  } else {
    spdlog::error("EquipItem - invalid actor");
  }
  return VarValue::None();
}

VarValue PapyrusActor::EquipItemEx(VarValue self,
                                   const std::vector<VarValue>& arguments)
{
  if (arguments.size() < 4) {
    spdlog::error("EquipItemEx requires at least 4 arguments");
    return VarValue::None();
  }

  auto actor = GetFormPtr<MpActor>(self);
  if (!actor) {
    spdlog::error("EquipItemEx - invalid actor");
    return VarValue::None();
  }

  auto worldState = actor->GetParent();
  if (!worldState) {
    spdlog::error("EquipItemEx - no WorldState attached");
    return VarValue::None();
  }

  auto lookupRes = GetRecordPtr(arguments[0]);

  if (!ValidateItemEquipability("EquipItemEx", worldState, lookupRes)) {
    return VarValue::None();
  }

  AddItemIfNotPresent(actor, lookupRes);

  SpSnippet(
    GetName(), "EquipItemEx",
    SpSnippetFunctionGen::SerializeArguments(arguments, actor->GetParent()),
    actor->GetFormId())
    .Execute(actor, SpSnippetMode::kNoReturnResult);
  return VarValue::None();
}

VarValue PapyrusActor::EquipSpell(VarValue self,
                                  const std::vector<VarValue>& arguments)
{
  if (arguments.size() < 2) {
    spdlog::error("EquipSpell requires at least 2 arguments");
    return VarValue::None();
  }

  auto lookupRes = GetRecordPtr(arguments[0]);
  if (!lookupRes.rec) {
    spdlog::error("EquipSpell - invalid form");
    return VarValue::None();
  }

  if (lookupRes.rec->GetType() != espm::SPEL::kType) {
    spdlog::error("EquipSpell - form is not a spell");
    return VarValue::None();
  }

  if (auto actor = GetFormPtr<MpActor>(self)) {
    // If no such spell in spell list, add one (this is standard behavior)
    auto baseId = lookupRes.ToGlobalId(lookupRes.rec->GetId());
    if (!actor->IsSpellLearned(baseId)) {
      actor->AddSpell(baseId);
    }

    SpSnippet(
      GetName(), "EquipSpell",
      SpSnippetFunctionGen::SerializeArguments(arguments, actor->GetParent()),
      actor->GetFormId())
      .Execute(actor, SpSnippetMode::kNoReturnResult);
  }

  return VarValue::None();
}

VarValue PapyrusActor::UnequipItem(VarValue self,
                                   const std::vector<VarValue>& arguments)
{
  if (arguments.size() < 3) {
    spdlog::error("UnequipItem requires at least 3 arguments");
    return VarValue::None();
  }

  if (auto actor = GetFormPtr<MpActor>(self)) {
    // Thornswood #10588. No game holds the outfit of an NPC the server runs.
    if (actor->IsServerControlled()) {
      const auto item = GetRecordPtr(arguments[0]);
      auto equipment = actor->GetEquipment();
      const auto itemId = item.rec ? item.ToGlobalId(item.rec->GetId()) : 0;
      if (std::erase_if(equipment.inv.entries, [itemId](const auto& entry) {
            return entry.baseId == itemId &&
              entry.GetWorn() != Inventory::Worn::None;
          })) {
        actor->ReplaceEquipment(equipment);
      }
      return VarValue::None();
    }
    SpSnippet(
      GetName(), "UnequipItem",
      SpSnippetFunctionGen::SerializeArguments(arguments, actor->GetParent()),
      actor->GetFormId())
      .Execute(actor, SpSnippetMode::kNoReturnResult);
  }
  return VarValue::None();
}

VarValue PapyrusActor::SetDontMove(VarValue self,
                                   const std::vector<VarValue>& arguments)
{
  if (auto actor = GetFormPtr<MpActor>(self)) {
    if (arguments.size() < 1) {
      throw std::runtime_error("SetDontMove requires at least one argument");
    }
    // Thornswood #10588. A spell that holds somebody where they stand does it
    // on the server, which moves the creatures and can tell everybody.
    if (const auto effect = RunningEffect(compatibilityPolicy.get(), self)) {
      static_cast<bool>(arguments[0].CastToBool())
        ? HoldByEffect(*actor, *effect, SpellHolds::Kind::Rooted)
        : EndHoldOfEffect(*actor, *effect, SpellHolds::Kind::Rooted);
      return VarValue::None();
    }
    SpSnippet(
      GetName(), "SetDontMove",
      SpSnippetFunctionGen::SerializeArguments(arguments, actor->GetParent()),
      actor->GetFormId())
      .Execute(actor, SpSnippetMode::kNoReturnResult);
  }
  return VarValue::None();
}

// THORNSWOOD (Thornswood #8190). Actor.GetActorBase is the actor's
// ObjectReference.GetBaseObject. IsSneaking reads the same state the
// movement update sends and the theft check asks.
VarValue PapyrusActor::GetActorBase(VarValue self,
                                    const std::vector<VarValue>& arguments)
{
  if (!GetFormPtr<MpActor>(self)) {
    return VarValue::None();
  }
  return PapyrusObjectReference().GetBaseObject(self, arguments);
}

VarValue PapyrusActor::IsSneaking(
  VarValue self, const std::vector<VarValue>& arguments) const noexcept
{
  auto actor = GetFormPtr<MpActor>(self);
  return VarValue(actor && actor->GetAnimationVariableBool("IsSneaking"));
}

VarValue PapyrusActor::IsDead(
  VarValue self, const std::vector<VarValue>& arguments) const noexcept
{
  if (auto _this = GetFormPtr<MpActor>(self)) {
    return VarValue(_this->IsDead());
  }
  return VarValue::None();
}

// THORNSWOOD (Thornswood #8190). Scripts and conditions must use
// the same hand order and the same weapon, spell and shield codes.
VarValue PapyrusActor::GetEquippedItemType(
  VarValue self, const std::vector<VarValue>& arguments)
{
  if (arguments.empty() || arguments[0].GetType() != VarValue::kType_Integer) {
    return VarValue(0);
  }
  const auto hand = static_cast<int32_t>(arguments[0]);
  auto actor = GetFormPtr<MpActor>(self);
  if (!actor || hand < 0 || hand > 1) {
    return VarValue(0);
  }
  ConditionFunctions::GetEquippedItemType condition;
  return VarValue(static_cast<int32_t>(condition.Execute(*actor, hand, 0, {})));
}

VarValue PapyrusActor::WornHasKeyword(VarValue self,
                                      const std::vector<VarValue>& arguments)
{
  if (auto actor = GetFormPtr<MpActor>(self)) {
    if (arguments.size() < 1) {
      throw std::runtime_error(
        "Actor.WornHasKeyword requires at least one argument");
    }

    const auto& keywordRec = GetRecordPtr(arguments[0]);
    if (!keywordRec.rec) {
      spdlog::error("Actor.WornHasKeyword - invalid keyword form");
      return VarValue(false);
    }

    const std::vector<Inventory::Entry>& entries =
      actor->GetEquipment().inv.entries;
    WorldState* worldState = actor->GetParent();
    for (const auto& entry : entries) {
      if (entry.GetWorn() != Inventory::Worn::None) {
        const espm::LookupResult res =
          worldState->GetEspm().GetBrowser().LookupById(entry.baseId);
        if (!res.rec) {
          return VarValue::None();
        }
        const auto keywordIds =
          res.GetGlobalKeywordIds(worldState->GetEspmCache());
        if (std::any_of(keywordIds.begin(), keywordIds.end(),
                        [&](uint32_t keywordId) {
                          return keywordId ==
                            keywordRec.ToGlobalId(keywordRec.rec->GetId());
                        })) {
          return VarValue(true);
        }
      }
    }
  }
  return VarValue(false);
}

VarValue PapyrusActor::AddToFaction(VarValue self,
                                    const std::vector<VarValue>& arguments)
{
  if (auto actor = GetFormPtr<MpActor>(self)) {
    auto worldState = actor->GetParent();
    if (!worldState) {
      throw std::runtime_error("Actor.AddToFaction - no WorldState attached");
    }

    if (arguments.size() < 1) {
      throw std::runtime_error("Actor.AddToFaction requires one argument");
    }

    const auto& factionRec = GetRecordPtr(arguments[0]);
    if (!factionRec.rec) {
      spdlog::error("Actor.AddToFaction - invalid faction form");
      return VarValue();
    }

    Faction resultFaction = Faction();
    resultFaction.formDesc = FormDesc::FromFormId(
      factionRec.ToGlobalId(factionRec.rec->GetId()), worldState->espmFiles);
    resultFaction.rank = 0;

    actor->AddToFaction(resultFaction);
  }
  return VarValue();
}

VarValue PapyrusActor::IsInFaction(VarValue self,
                                   const std::vector<VarValue>& arguments)
{
  if (auto actor = GetFormPtr<MpActor>(self)) {
    auto worldState = actor->GetParent();
    if (!worldState) {
      throw std::runtime_error("Actor.IsInFaction - no WorldState attached");
    }

    if (arguments.size() < 1) {
      throw std::runtime_error("Actor.IsInFaction requires one argument");
    }

    const auto& factionRec = GetRecordPtr(arguments[0]);
    if (!factionRec.rec) {
      spdlog::error("Actor.IsInFaction - invalid faction form");
      return VarValue(false);
    }

    return VarValue(actor->IsInFaction(FormDesc::FromFormId(
      factionRec.ToGlobalId(factionRec.rec->GetId()), worldState->espmFiles)));
  }
  return VarValue(false);
}

VarValue PapyrusActor::GetFactions(VarValue self,
                                   const std::vector<VarValue>& arguments)
{
  VarValue result = VarValue((uint8_t)VarValue::kType_ObjectArray);
  result.pArray = std::make_shared<std::vector<VarValue>>();

  if (auto actor = GetFormPtr<MpActor>(self)) {
    auto worldState = actor->GetParent();
    if (!worldState) {
      throw std::runtime_error("Actor.GetFactions - no WorldState attached");
    }

    if (arguments.size() < 2) {
      throw std::runtime_error("Actor.GetFactions requires two arguments");
    }

    auto minFactionRank = static_cast<int>(arguments[0]);
    auto maxFactionRank = static_cast<int>(arguments[1]);

    auto factions = actor->GetFactions(minFactionRank, maxFactionRank);
    for (auto faction : factions) {
      result.pArray->push_back(VarValue(std::make_shared<EspmGameObject>(
        worldState->GetEspm().GetBrowser().LookupById(
          faction.formDesc.ToFormId(worldState->espmFiles)))));
    }
  }
  return result;
}

VarValue PapyrusActor::GetFactionReaction(
  VarValue self, const std::vector<VarValue>& arguments)
{
  const auto actor = GetFormPtr<MpActor>(self);
  const auto other =
    arguments.empty() ? nullptr : GetFormPtr<MpActor>(arguments[0]);
  return VarValue(actor && other ? actor->GetFactionReaction(*other) : 0);
}

VarValue PapyrusActor::GetRelationshipRank(
  VarValue self, const std::vector<VarValue>& arguments)
{
  const auto actor = GetFormPtr<MpActor>(self);
  const auto other =
    arguments.empty() ? nullptr : GetFormPtr<MpActor>(arguments[0]);
  if (!actor || !other || !actor->GetParent()) {
    return VarValue(0);
  }
  return VarValue(actor->GetParent()->GetRelationshipRank(
    actor->GetBaseId(), other->GetBaseId()));
}

VarValue PapyrusActor::RemoveFromFaction(
  VarValue self, const std::vector<VarValue>& arguments)
{
  if (auto actor = GetFormPtr<MpActor>(self)) {
    auto worldState = actor->GetParent();
    if (!worldState) {
      throw std::runtime_error(
        "Actor.RemoveFromFaction - no WorldState attached");
    }

    if (arguments.size() < 1) {
      throw std::runtime_error(
        "Actor.RemoveFromFaction requires one argument");
    }

    const auto& factionRec = GetRecordPtr(arguments[0]);
    if (!factionRec.rec) {
      spdlog::error("Actor.RemoveFromFaction - invalid faction form");
      return VarValue();
    }

    const auto& factions = actor->GetChangeForm().factions;

    if (!factions.has_value()) {
      return VarValue();
    }

    actor->RemoveFromFaction(FormDesc::FromFormId(
      factionRec.ToGlobalId(factionRec.rec->GetId()), worldState->espmFiles));
  }
  return VarValue();
}

VarValue PapyrusActor::AddSpell(VarValue self,
                                const std::vector<VarValue>& arguments)
{
  // TODO: should we sync spell list in general? should we show spell add for
  // actor neighbors?

  if (auto actor = GetFormPtr<MpActor>(self)) {
    if (arguments.size() < 2) {
      throw std::runtime_error(
        "Actor.AddSpell requires at least two arguments");
    }

    const auto& spell = GetRecordPtr(arguments[0]);
    if (!spell.rec) {
      spdlog::error("Actor.AddSpell - invalid spell form");
      return VarValue(false);
    }

    if (spell.rec->GetType().ToString() != "SPEL") {
      spdlog::error("Actor.AddSpell - type expected to be SPEL, but it is {}",
                    spell.rec->GetType().ToString());
      return VarValue(false);
    }

    uint32_t spellId = spell.ToGlobalId(spell.rec->GetId());

    if (!actor->IsSpellLearned(spellId)) {
      actor->AddSpell(spellId);

      SpSnippet(GetName(), "AddSpell",
                SpSnippetFunctionGen::SerializeArguments(arguments,
                                                         actor->GetParent()),
                actor->GetFormId())
        .Execute(actor, SpSnippetMode::kNoReturnResult);

      return VarValue(true);
    }
  }

  return VarValue(false);
}

VarValue PapyrusActor::RemoveSpell(VarValue self,
                                   const std::vector<VarValue>& arguments)
{
  if (auto actor = GetFormPtr<MpActor>(self)) {
    if (arguments.size() < 1) {
      throw std::runtime_error(
        "Actor.RemoveSpell requires at least one argument");
    }

    const auto& spell = GetRecordPtr(arguments[0]);
    if (!spell.rec) {
      spdlog::error("Actor.RemoveSpell - invalid spell form");
      return VarValue(false);
    }

    if (spell.rec->GetType().ToString() != "SPEL") {
      spdlog::error(
        "Actor.RemoveSpell - type expected to be SPEL, but it is {}",
        spell.rec->GetType().ToString());
      return VarValue(false);
    }

    uint32_t spellId = spell.ToGlobalId(spell.rec->GetId());

    if (actor->IsSpellLearnedFromBase(spellId)) {
      spdlog::warn("Actor.RemoveSpell - can't remove spells inherited from "
                   "RACE/NPC_ records");
    } else if (actor->IsSpellLearned(spellId)) {
      actor->RemoveSpell(spellId);

      SpSnippet(GetName(), "RemoveSpell",
                SpSnippetFunctionGen::SerializeArguments(arguments,
                                                         actor->GetParent()),
                actor->GetFormId())
        .Execute(actor, SpSnippetMode::kNoReturnResult);

      return VarValue(true);
    }
  }
  return VarValue(false);
}

VarValue PapyrusActor::GetRace(VarValue self,
                               const std::vector<VarValue>& arguments)
{
  auto actor = GetFormPtr<MpActor>(self);
  if (!actor) {
    return VarValue::None();
  }

  uint32_t raceId = 0;

  if (auto appearance = actor->GetAppearance()) {
    raceId = appearance->raceId;
  } else {
    raceId = EvaluateTemplate<espm::NPC_::UseTraits>(
      actor->GetParent(), actor->GetBaseId(), actor->GetTemplateChain(),
      [](const auto& npcLookupResult, const auto& npcData) {
        return npcLookupResult.ToGlobalId(npcData.race);
      });
  }

  auto lookupRes =
    actor->GetParent()->GetEspm().GetBrowser().LookupById(raceId);

  if (!lookupRes.rec) {
    spdlog::error("Actor.GetRace - Race with id {:x} not found in espm",
                  raceId);
    return VarValue::None();
  }

  if (!(lookupRes.rec->GetType() == espm::RACE::kType)) {
    spdlog::error(
      "Actor.GetRace - Expected record {:x} to be RACE, but it is {}", raceId,
      lookupRes.rec->GetType().ToString());
    return VarValue::None();
  }

  return VarValue(std::make_shared<EspmGameObject>(lookupRes));
}

VarValue PapyrusActor::GetSpellCount(VarValue self,
                                     const std::vector<VarValue>& arguments)
{
  auto actor = GetFormPtr<MpActor>(self);
  if (!actor) {
    return VarValue(0);
  }

  std::vector<uint32_t> spellList = actor->GetSpellList();

  int countLearnedDuringGameplay = 0;
  for (auto spellId : spellList) {
    if (!actor->IsSpellLearnedFromBase(spellId)) {
      countLearnedDuringGameplay++;
    }
  }

  return VarValue(countLearnedDuringGameplay);
}

VarValue PapyrusActor::GetNthSpell(VarValue self,
                                   const std::vector<VarValue>& arguments)
{
  auto actor = GetFormPtr<MpActor>(self);
  if (!actor) {
    return VarValue::None();
  }

  if (arguments.empty()) {
    spdlog::error("GetNthSpell - expected at least 1 argument");
    return VarValue::None();
  }
  int n = static_cast<int>(arguments[0]);
  if (n < 0) {
    return VarValue::None();
  }

  std::vector<uint32_t> spellList = actor->GetSpellList();

  std::vector<uint32_t> spellsLearnedDuringGameplay;
  spellsLearnedDuringGameplay.reserve(spellList.size());
  for (auto spellId : spellList) {
    if (!actor->IsSpellLearnedFromBase(spellId)) {
      spellsLearnedDuringGameplay.push_back(spellId);
    }
  }

  if (n >= static_cast<int>(spellsLearnedDuringGameplay.size())) {
    return VarValue::None();
  }

  uint32_t spellId = spellsLearnedDuringGameplay[n];

  auto lookupRes =
    actor->GetParent()->GetEspm().GetBrowser().LookupById(spellId);

  if (!lookupRes.rec) {
    spdlog::error("GetNthSpell - Spell with id {:x} not found in espm",
                  spellId);
    return VarValue::None();
  }

  if (!(lookupRes.rec->GetType() == espm::SPEL::kType)) {
    spdlog::error(
      "GetNthSpell - Expected record {:x} to be SPEL, but it is {}", spellId,
      lookupRes.rec->GetType().ToString());
    return VarValue::None();
  }

  return VarValue(std::make_shared<EspmGameObject>(lookupRes));
}

VarValue PapyrusActor::Kill(VarValue self,
                            const std::vector<VarValue>& arguments)
{
  const auto actor = GetFormPtr<MpActor>(self);
  if (!actor) {
    return VarValue::None();
  }
  const auto killer =
    arguments.empty() ? nullptr : GetFormPtr<MpActor>(arguments[0]);
  const auto effect = compatibilityPolicy && self.HasMetaStackId()
    ? compatibilityPolicy->FindRunningEffect(self.GetMetaStackId())
    : nullptr;
  DealBlow(*actor, effect.get(), [&] {
    if (actor->IsGhost()) {
      actor->Kill(killer); // No blow reaches it, and Kill is none.
      return;
    }
    auto values = actor->GetChangeForm().actorValues;
    values.healthPercentage = 0.f;
    actor->NetSetPercentages(
      values, killer, std::vector<espm::ActorValue>{ espm::ActorValue::Health });
  });
  return VarValue::None();
}

VarValue PapyrusActor::SetGhost(VarValue self,
                                const std::vector<VarValue>& arguments)
{
  if (auto actor = GetFormPtr<MpActor>(self)) {
    actor->SetGhost(arguments.empty() ||
                    static_cast<bool>(arguments[0].CastToBool()));
  }
  return VarValue::None();
}

VarValue PapyrusActor::IsGhost(VarValue self,
                               const std::vector<VarValue>& arguments)
{
  const auto actor = GetFormPtr<MpActor>(self);
  return VarValue(actor && actor->IsGhost());
}

VarValue PapyrusActor::SetPlayerTeammate(
  VarValue self, const std::vector<VarValue>& arguments)
{
  // The one person of the game a teammate stands by. A server has many, so
  // whose creature this is comes from the effect that placed it
  // (EffectPlacedActorEvent). Somebody a spell lands on stands by its caster
  // while it lasts (Thornswood #10588: Command, Subjugate and Dominate).
  if (const auto actor = GetFormPtr<MpActor>(self)) {
    const auto effect = RunningEffect(compatibilityPolicy.get(), self);
    if (effect && effect->GetTargetId() == actor->GetFormId()) {
      const bool stands =
        arguments.empty() || static_cast<bool>(arguments[0].CastToBool());
      stands ? HoldByEffect(*actor, *effect, SpellHolds::Kind::Command)
             : EndHoldOfEffect(*actor, *effect, SpellHolds::Kind::Command);
    }
  }
  return VarValue::None();
}

VarValue PapyrusActor::IsHostileToActor(
  VarValue self, const std::vector<VarValue>& arguments)
{
  // An actor is hostile to whoever it is in a fight with, a person to
  // whoever struck them among them (Thornswood #9920).
  const auto actor = GetFormPtr<MpActor>(self);
  const auto other =
    arguments.empty() ? nullptr : GetFormPtr<MpActor>(arguments[0]);
  return VarValue(actor && other &&
                  actor->GetFightTarget() == other->GetFormId());
}

VarValue PapyrusActor::StartCombat(VarValue self,
                                   const std::vector<VarValue>& arguments)
{
  const auto actor = GetFormPtr<MpActor>(self);
  const auto target =
    arguments.empty() ? nullptr : GetFormPtr<MpActor>(arguments[0]);
  if (actor && target) {
    actor->RecordServerCombatTarget(target->GetFormId());
  }
  return VarValue::None();
}

VarValue PapyrusActor::IsInKillmove(VarValue self,
                                    const std::vector<VarValue>& arguments)
{
  // A killmove on the server is one message with the blow that kills
  // (MpActor::Kill): no actor is ever in one.
  return VarValue(false);
}

VarValue PapyrusActor::GetActorValue(VarValue self,
                                     const std::vector<VarValue>& arguments)
{
  if (arguments.empty()) {
    throw std::runtime_error("Actor.GetActorValue requires one argument");
  }
  const auto actor = GetFormPtr<MpActor>(self);
  if (!actor) {
    return VarValue(0.f);
  }
  const auto av = NamedValue("GetActorValue", arguments[0]);
  const auto& now = actor->GetChangeForm().actorValues;
  switch (av) {
    case espm::ActorValue::None:
      return VarValue(0.f);
    case espm::ActorValue::Health:
      return VarValue(now.healthPercentage *
                      actor->GetMaximumValues().health);
    case espm::ActorValue::Magicka:
      return VarValue(now.magickaPercentage *
                      actor->GetMaximumValues().magicka);
    case espm::ActorValue::Stamina:
      return VarValue(now.staminaPercentage *
                      actor->GetMaximumValues().stamina);
    case espm::ActorValue::SpeedMult:
      return VarValue(100.f + ActorCombatValues::Get(*actor, av));
    default:
      return VarValue(ActorCombatValues::Get(*actor, av));
  }
}

VarValue PapyrusActor::ModActorValue(VarValue self,
                                     const std::vector<VarValue>& arguments)
{
  if (arguments.size() < 2) {
    throw std::runtime_error("Actor.ModActorValue requires two arguments");
  }
  if (const auto actor = GetFormPtr<MpActor>(self)) {
    actor->ModActorValue(
      NamedValue("ModActorValue", arguments[0]),
      static_cast<float>(static_cast<double>(arguments[1].CastToFloat())));
  }
  return VarValue::None();
}

VarValue PapyrusActor::IsCommandedActor(VarValue self,
                                        const std::vector<VarValue>& arguments)
{
  const auto actor = GetFormPtr<MpActor>(self);
  return VarValue(actor && PerkEntryPoints::IsCommanded(*actor));
}

VarValue PapyrusActor::IsPlayerTeammate(VarValue self,
                                        const std::vector<VarValue>& arguments)
{
  // Those that stand by somebody on the server are what they summoned
  // (SetPlayerTeammate).
  return IsCommandedActor(self, arguments);
}

VarValue PapyrusActor::IsInCombat(VarValue self,
                                  const std::vector<VarValue>& arguments)
{
  const auto actor = GetFormPtr<MpActor>(self);
  return VarValue(actor && actor->GetFightTarget() != 0);
}

VarValue PapyrusActor::SetCriticalStage(VarValue self,
                                        const std::vector<VarValue>& arguments)
{
  if (arguments.empty()) {
    throw std::runtime_error("Actor.SetCriticalStage requires one argument");
  }
  if (const auto actor = GetFormPtr<MpActor>(self)) {
    actor->SetCriticalStage(static_cast<int>(arguments[0].CastToInt()));
  }
  return VarValue::None();
}

VarValue PapyrusActor::AttachAshPile(VarValue self,
                                     const std::vector<VarValue>& arguments)
{
  // DefaultAshPile1, which the game takes when a script names none.
  constexpr uint32_t kDefaultAshPile = 0x1b;
  if (const auto actor = GetFormPtr<MpActor>(self)) {
    const auto pile =
      arguments.empty() ? espm::LookupResult() : GetRecordPtr(arguments[0]);
    actor->AttachAshPile(pile.rec ? pile.ToGlobalId(pile.rec->GetId())
                                  : kDefaultAshPile);
  }
  return VarValue::None();
}

VarValue PapyrusActor::TrapSoul(VarValue self,
                                const std::vector<VarValue>& arguments)
{
  const auto trapper = GetFormPtr<MpActor>(self);
  const auto victim =
    arguments.empty() ? nullptr : GetFormPtr<MpActor>(arguments[0]);
  if (!trapper || !victim || !SoulTrap::Trap(*trapper, *victim)) {
    return VarValue(false);
  }
  // The game's own words (its sSoulCaptured setting), which it shows itself.
  SpSnippet("Debug", "Notification", { std::string("Soul captured!") })
    .Execute(trapper, SpSnippetMode::kNoReturnResult);
  return VarValue(true);
}

VarValue PapyrusActor::GetBaseActorValue(
  VarValue self, const std::vector<VarValue>& arguments)
{
  if (arguments.empty()) {
    throw std::runtime_error("Actor.GetBaseActorValue requires one argument");
  }
  const auto actor = GetFormPtr<MpActor>(self);
  const auto av = NamedValue("GetBaseActorValue", arguments[0]);
  if (!actor || av == espm::ActorValue::None) {
    return VarValue(0.f);
  }
  // Without what a spell, a potion or a script holds on it for a time.
  if (av != espm::ActorValue::Health && av != espm::ActorValue::Magicka &&
      av != espm::ActorValue::Stamina) {
    return VarValue(ActorCombatValues::Get(*actor, av) -
                    actor->GetHeldValueDelta(av));
  }
  constexpr uint32_t kPersonBase = 0x7;
  const auto& adds = actor->GetGamemodeValueAdds();
  const auto it = adds.find(av);
  const float earned =
    actor->GetBaseId() == kPersonBase && it != adds.end() ? it->second : 0.f;
  return VarValue(actor->GetBaseValues().GetValue(av) + earned);
}

VarValue PapyrusActor::GetLevel(VarValue self,
                                const std::vector<VarValue>& arguments)
{
  const auto actor = GetFormPtr<MpActor>(self);
  const auto level = actor ? PerkEntryPoints::LevelOf(*actor) : std::nullopt;
  return VarValue(static_cast<int32_t>(level.value_or(1)));
}

VarValue PapyrusActor::SetFactionRank(VarValue self,
                                      const std::vector<VarValue>& arguments)
{
  if (arguments.size() < 2) {
    throw std::runtime_error("Actor.SetFactionRank requires two arguments");
  }
  const auto actor = GetFormPtr<MpActor>(self);
  const auto faction = GetRecordPtr(arguments[0]);
  if (!actor || !faction.rec) {
    return VarValue::None();
  }
  const auto desc = FormDesc::FromFormId(
    faction.ToGlobalId(faction.rec->GetId()), actor->GetParent()->espmFiles);
  Faction joined;
  joined.formDesc = desc;
  joined.rank =
    static_cast<int8_t>(static_cast<int>(arguments[1].CastToInt()));
  if (actor->IsInFaction(desc)) {
    actor->RemoveFromFaction(desc);
  }
  actor->AddToFaction(joined);
  return VarValue::None();
}

VarValue PapyrusActor::GetEquippedSpell(VarValue self,
                                        const std::vector<VarValue>& arguments)
{
  const auto actor = GetFormPtr<MpActor>(self);
  if (!actor || arguments.empty()) {
    return VarValue::None();
  }
  // 0 the left hand, 1 the right. The others are the shout's and a power's.
  const auto source = static_cast<int32_t>(arguments[0].CastToInt());
  const auto& equipment = actor->GetEquipment();
  const auto spellId = source == 0 ? equipment.leftSpell
    : source == 1                  ? equipment.rightSpell
                                   : std::nullopt;
  if (!spellId || *spellId == 0) {
    return VarValue::None();
  }
  const auto spell =
    actor->GetParent()->GetEspm().GetBrowser().LookupById(*spellId);
  return spell.rec ? VarValue(std::make_shared<EspmGameObject>(spell))
                   : VarValue::None();
}

VarValue PapyrusActor::GetEquippedWeapon(
  VarValue self, const std::vector<VarValue>& arguments)
{
  const auto actor = GetFormPtr<MpActor>(self);
  if (!actor) {
    return VarValue::None();
  }
  const bool left =
    !arguments.empty() && static_cast<bool>(arguments[0].CastToBool());
  return ItemOrNone(*actor, actor->GetEquippedWeapon()[left ? 0 : 1]);
}

VarValue PapyrusActor::GetEquippedShield(
  VarValue self, const std::vector<VarValue>& arguments)
{
  const auto actor = GetFormPtr<MpActor>(self);
  return actor ? ItemOrNone(*actor, actor->GetEquippedShield()[0])
               : VarValue::None();
}

VarValue PapyrusActor::DoCombatSpellApply(
  VarValue self, const std::vector<VarValue>& arguments)
{
  if (arguments.size() < 2) {
    throw std::runtime_error(
      "Actor.DoCombatSpellApply requires two arguments");
  }
  const auto actor = GetFormPtr<MpActor>(self);
  const auto spell = GetRecordPtr(arguments[0]);
  const auto target = GetFormPtr<MpObjectReference>(arguments[1]);
  if (actor && spell.rec && target) {
    ScriptedCast::Cast(*actor, *target, spell.ToGlobalId(spell.rec->GetId()));
  }
  return VarValue::None();
}

VarValue PapyrusActor::DispelSpell(VarValue self,
                                   const std::vector<VarValue>& arguments)
{
  if (arguments.empty()) {
    throw std::runtime_error("Actor.DispelSpell requires one argument");
  }
  const auto actor = GetFormPtr<MpActor>(self);
  const auto spell = GetRecordPtr(arguments[0]);
  return VarValue(
    actor && spell.rec &&
    ActiveEffects::EndSpell(*actor, spell.ToGlobalId(spell.rec->GetId())));
}

VarValue PapyrusActor::DispelAllSpells(VarValue self,
                                       const std::vector<VarValue>& arguments)
{
  if (const auto actor = GetFormPtr<MpActor>(self)) {
    ActiveEffects::EndEverySpell(*actor);
  }
  return VarValue::None();
}

VarValue PapyrusActor::StopCombat(VarValue self,
                                  const std::vector<VarValue>& arguments)
{
  if (const auto actor = GetFormPtr<MpActor>(self)) {
    actor->ForgetServerCombatTarget();
  }
  return VarValue::None();
}

VarValue PapyrusActor::SetHeadTracking(VarValue self,
                                       const std::vector<VarValue>& arguments)
{
  // Whether an actor's head turns to what it notices is each game's to draw.
  return VarValue::None();
}

VarValue PapyrusActor::KeepOffsetFromActor(
  VarValue self, const std::vector<VarValue>& arguments)
{
  if (arguments.size() < 4) {
    throw std::runtime_error(
      "Actor.KeepOffsetFromActor requires the actor and "
      "how far to stay from it");
  }
  const auto actor = GetFormPtr<MpActor>(self);
  const auto effect = RunningEffect(compatibilityPolicy.get(), self);
  if (!actor || !effect || GetFormPtr<MpActor>(arguments[0]) != actor) {
    static bool said = false;
    if (!std::exchange(said, true)) {
      spdlog::warn("Actor.KeepOffsetFromActor - the server has nobody follow "
                   "somebody else for a script (said once)");
    }
    return VarValue::None();
  }
  // Odin keeps an actor at an offset from itself: none holds it where it
  // stands (Immobilize), and one ahead of it has it run on without end
  // (Dazzling Flash).
  const bool still = std::all_of(
    arguments.begin() + 1, arguments.begin() + 4, [](const VarValue& offset) {
      return static_cast<double>(offset.CastToFloat()) == 0.0;
    });
  HoldByEffect(*actor, *effect,
               still ? SpellHolds::Kind::Rooted : SpellHolds::Kind::Blind);
  return VarValue::None();
}

VarValue PapyrusActor::ClearKeepOffsetFromActor(
  VarValue self, const std::vector<VarValue>& arguments)
{
  const auto actor = GetFormPtr<MpActor>(self);
  if (const auto effect = RunningEffect(compatibilityPolicy.get(), self);
      actor && effect) {
    EndHoldOfEffect(*actor, *effect, SpellHolds::Kind::Rooted);
    EndHoldOfEffect(*actor, *effect, SpellHolds::Kind::Blind);
  }
  return VarValue::None();
}

void PapyrusActor::Register(
  VirtualMachine& vm, std::shared_ptr<IPapyrusCompatibilityPolicy> policy)
{
  compatibilityPolicy = policy;

  // Thornswood #10588. The game's scripts use either name of the first.
  AddMethod(vm, "GetBaseActorValue", &PapyrusActor::GetBaseActorValue);
  AddMethod(vm, "GetBaseAV", &PapyrusActor::GetBaseActorValue);
  AddMethod(vm, "GetLevel", &PapyrusActor::GetLevel);
  AddMethod(vm, "SetFactionRank", &PapyrusActor::SetFactionRank);
  AddMethod(vm, "GetEquippedSpell", &PapyrusActor::GetEquippedSpell);
  AddMethod(vm, "GetEquippedWeapon", &PapyrusActor::GetEquippedWeapon);
  AddMethod(vm, "GetEquippedShield", &PapyrusActor::GetEquippedShield);
  AddMethod(vm, "DoCombatSpellApply", &PapyrusActor::DoCombatSpellApply);
  AddMethod(vm, "DispelSpell", &PapyrusActor::DispelSpell);
  AddMethod(vm, "DispelAllSpells", &PapyrusActor::DispelAllSpells);
  AddMethod(vm, "StopCombat", &PapyrusActor::StopCombat);
  AddMethod(vm, "SetHeadTracking", &PapyrusActor::SetHeadTracking);
  AddMethod(vm, "KeepOffsetFromActor", &PapyrusActor::KeepOffsetFromActor);
  AddMethod(vm, "ClearKeepOffsetFromActor",
            &PapyrusActor::ClearKeepOffsetFromActor);
  AddMethod(vm, "Kill", &PapyrusActor::Kill);
  AddMethod(vm, "SetGhost", &PapyrusActor::SetGhost);
  AddMethod(vm, "IsGhost", &PapyrusActor::IsGhost);
  AddMethod(vm, "SetPlayerTeammate", &PapyrusActor::SetPlayerTeammate);
  AddMethod(vm, "IsHostileToActor", &PapyrusActor::IsHostileToActor);
  AddMethod(vm, "StartCombat", &PapyrusActor::StartCombat);
  AddMethod(vm, "IsInKillmove", &PapyrusActor::IsInKillmove);
  // Thornswood #9919. The game's scripts use either name of these.
  AddMethod(vm, "GetActorValue", &PapyrusActor::GetActorValue);
  AddMethod(vm, "GetAV", &PapyrusActor::GetActorValue);
  AddMethod(vm, "ModActorValue", &PapyrusActor::ModActorValue);
  AddMethod(vm, "ModAV", &PapyrusActor::ModActorValue);
  AddMethod(vm, "SetAV", &PapyrusActor::SetActorValue);
  AddMethod(vm, "DamageAV", &PapyrusActor::DamageActorValue);
  AddMethod(vm, "RestoreAV", &PapyrusActor::RestoreActorValue);
  AddMethod(vm, "IsCommandedActor", &PapyrusActor::IsCommandedActor);
  AddMethod(vm, "IsPlayerTeammate", &PapyrusActor::IsPlayerTeammate);
  AddMethod(vm, "IsInCombat", &PapyrusActor::IsInCombat);
  AddMethod(vm, "SetCriticalStage", &PapyrusActor::SetCriticalStage);
  AddMethod(vm, "AttachAshPile", &PapyrusActor::AttachAshPile);
  AddMethod(vm, "TrapSoul", &PapyrusActor::TrapSoul);
  // The stages SetCriticalStage takes, as Actor.psc numbers them.
  int stage = 0;
  for (const auto name :
       { "get CritStage_None", "get CritStage_GooStart", "get CritStage_GooEnd",
         "get CritStage_DisintegrateStart",
         "get CritStage_DisintegrateEnd" }) {
    vm.RegisterFunction(GetName(), name, FunctionType::Method,
                        [stage](VarValue, const std::vector<VarValue>&) {
                          return VarValue(stage);
                        });
    ++stage;
  }
  AddMethod(vm, "IsWeaponDrawn", &PapyrusActor::IsWeaponDrawn);
  AddMethod(vm, "DrawWeapon", &PapyrusActor::DrawWeapon);
  AddMethod(vm, "UnequipAll", &PapyrusActor::UnequipAll);
  AddMethod(vm, "PlayIdle", &PapyrusActor::PlayIdle);
  AddMethod(vm, "GetSitState", &PapyrusActor::GetSitState);
  AddMethod(vm, "RestoreActorValue", &PapyrusActor::RestoreActorValue);
  AddMethod(vm, "SetActorValue", &PapyrusActor::SetActorValue);
  AddMethod(vm, "DamageActorValue", &PapyrusActor::DamageActorValue);
  AddMethod(vm, "IsEquipped", &PapyrusActor::IsEquipped);
  AddMethod(vm, "GetActorValuePercentage",
            &PapyrusActor::GetActorValuePercentage);
  AddMethod(vm, "SetAlpha", &PapyrusActor::SetAlpha);
  AddMethod(vm, "EquipItem", &PapyrusActor::EquipItem);
  AddMethod(vm, "EquipItemEx", &PapyrusActor::EquipItemEx);
  AddMethod(vm, "EquipSpell", &PapyrusActor::EquipSpell);
  AddMethod(vm, "UnequipItem", &PapyrusActor::UnequipItem);
  AddMethod(vm, "SetDontMove", &PapyrusActor::SetDontMove);
  AddMethod(vm, "IsDead", &PapyrusActor::IsDead);
  AddMethod(vm, "GetActorBase", &PapyrusActor::GetActorBase);
  AddMethod(vm, "IsSneaking", &PapyrusActor::IsSneaking);
  AddMethod(vm, "GetEquippedItemType", &PapyrusActor::GetEquippedItemType);
  AddMethod(vm, "WornHasKeyword", &PapyrusActor::WornHasKeyword);
  AddMethod(vm, "AddToFaction", &PapyrusActor::AddToFaction);
  AddMethod(vm, "IsInFaction", &PapyrusActor::IsInFaction);
  AddMethod(vm, "GetFactions", &PapyrusActor::GetFactions);
  AddMethod(vm, "GetFactionReaction", &PapyrusActor::GetFactionReaction);
  AddMethod(vm, "GetRelationshipRank", &PapyrusActor::GetRelationshipRank);
  AddMethod(vm, "RemoveFromFaction", &PapyrusActor::RemoveFromFaction);
  AddMethod(vm, "AddSpell", &PapyrusActor::AddSpell);
  AddMethod(vm, "RemoveSpell", &PapyrusActor::RemoveSpell);
  AddMethod(vm, "GetRace", &PapyrusActor::GetRace);
  AddMethod(vm, "GetSpellCount", &PapyrusActor::GetSpellCount);
  AddMethod(vm, "GetNthSpell", &PapyrusActor::GetNthSpell);
}
