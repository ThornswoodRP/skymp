#include "PapyrusObjectReference.h"

#include "ActiveEffects.h"
#include "Explosions.h"
#include "FormCallbacks.h"
#include "LeveledListUtils.h"
#include "LocationalData.h"
#include "MagicEffectScripts.h"
#include "MpActor.h"
#include "MpObjectReference.h"
#include "PapyrusFormList.h"
#include "SpSnippetFunctionGen.h"
#include "WorldState.h"
#include "gamemode_events/EffectPlacedActorEvent.h"
#include "libespm/ECZN.h"
#include "libespm/GroupUtils.h"
#include "script_objects/EspmGameObject.h"
#include "script_objects/MpFormGameObject.h"
#include <TimeUtils.h>
#include <algorithm>
#include <array>
#include <cstring>
#include <limits>
#include <set>

namespace {
// THORNSWOOD PATCH (Thornswood #8355). A count as a script reads it. The
// pack's counts are 64-bit (Inventory::GetItemCount), and a Papyrus Int is
// a signed 32-bit number, so a count the Int cannot hold is answered as the
// most it holds: every "at least N" a script can write still reads true,
// where a plain cast wrapped it to a negative or a small number.
int32_t ScriptCount(uint64_t count)
{
  constexpr auto kMost =
    static_cast<uint64_t>(std::numeric_limits<int32_t>::max());
  return static_cast<int32_t>(count > kMost ? kMost : count);
}
}

VarValue PapyrusObjectReference::IsHarvested(
  VarValue self, const std::vector<VarValue>& arguments)
{
  auto selfRefr = GetFormPtr<MpObjectReference>(self);
  return VarValue(selfRefr && selfRefr->IsHarvested());
}

VarValue PapyrusObjectReference::IsDisabled(
  VarValue self, const std::vector<VarValue>& arguments)
{
  auto selfRefr = GetFormPtr<MpObjectReference>(self);
  return VarValue(selfRefr && selfRefr->IsDisabled());
}

VarValue PapyrusObjectReference::IsEnabled(
  VarValue self, const std::vector<VarValue>&)
{
  auto selfRefr = GetFormPtr<MpObjectReference>(self);
  return VarValue(selfRefr && !selfRefr->IsDisabled() && !selfRefr->IsDeleted());
}

VarValue PapyrusObjectReference::IsDeleted(
  VarValue self, const std::vector<VarValue>& arguments)
{
  auto selfRefr = GetFormPtr<MpObjectReference>(self);
  return VarValue(selfRefr && selfRefr->IsDeleted());
}

VarValue PapyrusObjectReference::GetScale(
  VarValue self, const std::vector<VarValue>& arguments)
{
  return VarValue(1.f);
}

VarValue PapyrusObjectReference::SetScale(
  VarValue self, const std::vector<VarValue>& arguments)
{
  return VarValue::None();
}

VarValue PapyrusObjectReference::EnableNoWait(
  VarValue self, const std::vector<VarValue>& arguments)
{
  // THORNSWOOD (Thornswood #8917). This did nothing. In the game it is Enable
  // that does not wait for the fade, and no script waits for a fade here.
  return Enable(self, arguments);
}

VarValue PapyrusObjectReference::DisableNoWait(
  VarValue self, const std::vector<VarValue>& arguments)
{
  // THORNSWOOD (Thornswood #8917). This did nothing. In the game it is Disable
  // that does not wait for the fade, and no script waits for a fade here.
  return Disable(self, arguments);
}

namespace {
// The game refuses to switch a reference that follows an enable parent: it
// goes on and off with the parent alone (Thornswood #9964).
bool FollowsEnableParent(const char* funcName, MpObjectReference* refr)
{
  if (!refr || refr->AsActor() ||
      !refr->GetParent()->HasEnableParent(refr->GetFormId())) {
    return false;
  }
  spdlog::info("{} {:x} - it follows an enable parent, so the script's call "
               "does nothing",
               funcName, refr->GetFormId());
  return true;
}

// Everybody whose game shows the reference, or something that follows it as
// its enable parent, runs the same call (Thornswood #8917).
void SwitchForPeople(const char* className, const char* funcName,
                     MpObjectReference* refr,
                     const std::vector<VarValue>& arguments)
{
  if (!refr || !refr->IsEspmForm() || refr->AsActor()) {
    return;
  }
  auto serializedArgs =
    SpSnippetFunctionGen::SerializeArguments(arguments, refr->GetParent());
  for (auto person : refr->GetParent()->GetPeopleToTellOfSwitch(*refr)) {
    SpSnippet(className, funcName, serializedArgs, refr->GetFormId())
      .Execute(person, SpSnippetMode::kNoReturnResult);
  }
}

bool GetIsItemWithLightCarryableFlagChecked(
  WorldState* worldState, const espm::LookupResult& lookupRes)
{
  if (!lookupRes.rec) {
    return false;
  }

  if (!espm::utils::IsItem(lookupRes.rec->GetType())) {
    return false;
  }

  if (espm::utils::Is<espm::LIGH>(lookupRes.rec->GetType())) {
    auto res = espm::Convert<espm::LIGH>(lookupRes.rec)
                 ->GetData(worldState->GetEspmCache());
    bool isTorch = res.data.flags & espm::LIGH::Flags::CanBeCarried;
    if (!isTorch) {
      return false;
    }
  }

  return true;
}
}

VarValue PapyrusObjectReference::AddItem(
  VarValue self, const std::vector<VarValue>& arguments)
{
  if (arguments.size() < 3) {
    spdlog::error("PapyrusObjectReference::AddItem - not enough arguments");
    return VarValue::None();
  }

  // THORNSWOOD (Thornswood #8404). AddItem of an item that is its own
  // reference moves that very item here, from the world or another pack.
  if (auto itemRefr = GetFormPtr<MpObjectReference>(arguments[0])) {
    auto selfRefr = GetFormPtr<MpObjectReference>(self);
    if (selfRefr && selfRefr->GetParent() &&
        MpObjectReference::MoveOwnItem(*selfRefr->GetParent(),
                                       itemRefr->GetFormId(), selfRefr)) {
      return VarValue::None();
    }
  }

  const auto& item = GetRecordPtr(arguments[0]);
  auto count = static_cast<int>(arguments[1]);
  bool silent = static_cast<bool>(arguments[2].CastToBool());
  auto selfRefr = GetFormPtr<MpObjectReference>(self);

  auto worldState = selfRefr->GetParent();
  if (!worldState) {
    throw std::runtime_error("AddItem - no WorldState attached");
  }

  if (!selfRefr || !item.rec || count <= 0)
    return VarValue::None();

  if (!espm::utils::Is<espm::FLST>(item.rec->GetType()) &&
      !espm::utils::Is<espm::LVLI>(item.rec->GetType())) {
    if (!GetIsItemWithLightCarryableFlagChecked(worldState, item)) {
      throw std::runtime_error("AddItem - form is not an item");
    }
  }

  std::vector<uint32_t> formIds;
  bool runSkympHacks = false;

  if (espm::Convert<espm::FLST>(item.rec)) {
    // Global formIds, with what scripts added to the list
    std::vector<uint32_t> tempFormIds =
      PapyrusFormList::GetForms(item, worldState);

    // Remove ids that belong to non-item records
    tempFormIds.erase(
      std::remove_if(tempFormIds.begin(), tempFormIds.end(),
                     [&](uint32_t formId) {
                       auto lookupRes =
                         worldState->GetEspm().GetBrowser().LookupById(formId);
                       return !GetIsItemWithLightCarryableFlagChecked(
                         worldState, lookupRes);
                     }),
      tempFormIds.end());

    formIds = std::move(tempFormIds);
  } else {
    formIds.emplace_back(item.ToGlobalId(item.rec->GetId()));
    runSkympHacks = true;
  }

  std::vector<Inventory::Entry> additions;
  for (auto itemId : formIds) {
    auto resultItemLookupRes =
      worldState->GetEspm().GetBrowser().LookupById(itemId);
    auto leveledItem = espm::Convert<espm::LVLI>(resultItemLookupRes.rec);
    if (leveledItem) {
      const auto kCountMult = 1;
      auto map = LeveledListUtils::EvaluateListRecurse(
        worldState->GetEspm().GetBrowser(), resultItemLookupRes, kCountMult,
        LeveledListUtils::kPlayerCharacterLevel, nullptr,
        &worldState->scriptAddedForms);
      for (auto& p : map) {
        additions.emplace_back(p.first, p.second);
      }
    } else {
      additions.emplace_back(itemId, count);
    }
  }

  // Refuse a scripted list as a whole before granting any of its items.
  // Retain one OnItemAdded callback per entry on a successful list.
  selfRefr->CheckItemsAdmission(selfRefr->GetInventory(), additions);
  for (const auto& entry : additions) {
    selfRefr->AddItem(entry.baseId, entry.count);
  }

  if (runSkympHacks) {
    if (!silent && count > 0) {
      if (auto actor = selfRefr->AsActor()) {
        auto args = SpSnippetFunctionGen::SerializeArguments(
          arguments, actor->GetParent());
        (void)SpSnippet("SkympHacks", "AddItem", args)
          .Execute(actor, SpSnippetMode::kNoReturnResult);
      }
    }
  }

  return VarValue::None();
}

VarValue PapyrusObjectReference::RemoveItem(
  VarValue self, const std::vector<VarValue>& arguments)
{
  if (arguments.size() < 4) {
    spdlog::error("PapyrusObjectReference::RemoveItem - not enough arguments");
    return VarValue::None();
  }

  // THORNSWOOD (Thornswood #8404). RemoveItem of an item that is its own
  // reference and is in this pack moves that very item to akOtherContainer,
  // or uses it up when there is none.
  if (auto itemRefr = GetFormPtr<MpObjectReference>(arguments[0])) {
    auto selfRefr = GetFormPtr<MpObjectReference>(self);
    auto world = selfRefr ? selfRefr->GetParent() : nullptr;
    if (world &&
        world->GetItemHolder(itemRefr->GetFormId()) ==
          selfRefr->GetFormId() &&
        MpObjectReference::MoveOwnItem(
          *world, itemRefr->GetFormId(),
          GetFormPtr<MpObjectReference>(arguments[3]))) {
      return VarValue::None();
    }
  }

  const auto& item = GetRecordPtr(arguments[0]);
  auto count = static_cast<int>(arguments[1]);
  auto selfRefr = GetFormPtr<MpObjectReference>(self);
  bool silent = static_cast<bool>(arguments[2].CastToBool());
  auto refrToAdd = GetFormPtr<MpObjectReference>(arguments[3]);

  auto worldState = selfRefr->GetParent();
  if (!worldState) {
    spdlog::error("RemoveItem {:x} - no WorldState attached",
                  selfRefr->GetFormId());
    return VarValue::None();
  }

  if (!selfRefr || !item.rec)
    return VarValue::None();

  if (!espm::utils::Is<espm::FLST>(item.rec->GetType())) {
    if (!espm::utils::IsItem(item.rec->GetType())) {
      spdlog::error("RemoveItem {:x} - form {:x} is not an item, it is {}",
                    selfRefr->GetFormId(), item.ToGlobalId(item.rec->GetId()),
                    item.rec->GetType().ToString());
      return VarValue::None();
    }
  }

  if (espm::utils::Is<espm::LIGH>(item.rec->GetType())) {
    auto res =
      espm::Convert<espm::LIGH>(item.rec)->GetData(worldState->GetEspmCache());
    bool isTorch = res.data.flags & espm::LIGH::Flags::CanBeCarried;
    if (!isTorch) {
      spdlog::error(
        "RemoveItem {:x} - form {:x} is LIGH without CanBeCarried flag",
        selfRefr->GetFormId(), item.ToGlobalId(item.rec->GetId()));
      return VarValue::None();
    }
  }

  std::vector<uint32_t> formIds;
  bool runSkympHacks = false;

  if (espm::Convert<espm::FLST>(item.rec)) {
    // Global formIds, with what scripts added to the list
    std::vector<uint32_t> tempFormIds =
      PapyrusFormList::GetForms(item, worldState);

    // Remove ids that belong to non-item records
    tempFormIds.erase(
      std::remove_if(tempFormIds.begin(), tempFormIds.end(),
                     [&](uint32_t formId) {
                       auto lookupRes =
                         worldState->GetEspm().GetBrowser().LookupById(formId);
                       return !GetIsItemWithLightCarryableFlagChecked(
                         worldState, lookupRes);
                     }),
      tempFormIds.end());

    formIds = tempFormIds;
  } else {
    formIds.emplace_back(item.ToGlobalId(item.rec->GetId()));
    runSkympHacks = true;
  }

  // Thornswood #8390: RemoveItem takes what GetItemCount counted, from every
  // stack that holds it (Inventory::StacksForScriptRemoval). It asked only
  // the plain stack for the whole count, so with 3 plain and 5 named, a
  // removal of 5 or of all was refused and nothing was taken. A negative
  // count takes all, which can be more than one entry holds; each stack is
  // its own entry, so none passes it (#8355).
  // Inherited NPC gear stays out of a removal to somewhere: combat ownership
  // includes it, but that is not a transfer allowance, and RemoveItems
  // refuses it. A null destination is trusted script destruction.
  const auto selfActor = selfRefr->AsActor();
  const bool keepNpcEquipment =
    refrToAdd && selfActor && !selfActor->IsCreatedAsPlayer();
  const uint64_t wanted =
    count < 0 ? Inventory::kAllOfIt : static_cast<uint64_t>(count);
  for (auto itemId : formIds) {
    const auto entries = selfRefr->GetInventory().StacksForScriptRemoval(
      itemId, wanted, keepNpcEquipment);
    if (!entries.empty()) {
      selfRefr->RemoveItems(entries, refrToAdd);
    }
  }

  if (runSkympHacks) {
    if (!silent && count > 0) {
      if (auto actor = selfRefr->AsActor()) {
        auto args = SpSnippetFunctionGen::SerializeArguments(
          arguments, actor->GetParent());
        (void)SpSnippet("SkympHacks", "RemoveItem", args)
          .Execute(actor, SpSnippetMode::kNoReturnResult);
      }
    }
  }

  return VarValue::None();
}

VarValue PapyrusObjectReference::RemoveAllItems(
  VarValue self, const std::vector<VarValue>& arguments)
{
  if (arguments.size() < 3) {
    spdlog::error(
      "PapyrusObjectReference::RemoveAllItems - not enough arguments");
    return VarValue::None();
  }

  auto selfRefr = GetFormPtr<MpObjectReference>(self);
  if (selfRefr) {
    auto targetRefr = GetFormPtr<MpObjectReference>(arguments[0]);

    spdlog::trace("PapyrusObjectReference::RemoveAllItems - targetRefr={:x}",
                  targetRefr ? targetRefr->GetFormId() : 0);

    // TODO: implement these arguments
    bool abKeepOwnership = static_cast<bool>(arguments[1].CastToBool());
    bool abRemoveQuestItems = static_cast<bool>(arguments[2].CastToBool());
    (void)abKeepOwnership;
    (void)abRemoveQuestItems;

    selfRefr->RemoveAllItems(targetRefr);
  }
  return VarValue::None();
}

VarValue PapyrusObjectReference::GetItemCount(
  VarValue self, const std::vector<VarValue>& arguments)
{
  if (arguments.size() >= 1) {
    auto selfRefr = GetFormPtr<MpObjectReference>(self);
    if (!selfRefr) {
      spdlog::warn("GetItemCount: self is not a reference");
      return VarValue(0);
    }
    auto& form = GetRecordPtr(arguments[0]);
    if (!form.rec) {
      spdlog::warn("GetItemCount: failed to extract form with GetRecordPtr");
      return VarValue(0);
    }
    std::vector<uint32_t> formIds;

    if (espm::Convert<espm::FLST>(form.rec)) {
      formIds = PapyrusFormList::GetForms(form, selfRefr->GetParent());
    } else {
      formIds.emplace_back(form.ToGlobalId(form.rec->GetId()));
    }

    uint64_t count = 0;
    for (auto& formId : formIds) {
      count += selfRefr->GetInventory().GetItemCount(formId);
    }
    return VarValue(ScriptCount(count));
  }
  return VarValue(0);
}

VarValue PapyrusObjectReference::GetAnimationVariableBool(
  VarValue self, const std::vector<VarValue>& arguments)
{
  auto selfRefr = GetFormPtr<MpObjectReference>(self);

  if (arguments.size() >= 1 &&
      arguments[0].GetType() == VarValue::kType_String) {
    auto animVarName = static_cast<const char*>(arguments[0]);
    return VarValue(selfRefr->GetAnimationVariableBool(animVarName));
  }
  return VarValue(false);
}

VarValue PapyrusObjectReference::PushActorAway(
  VarValue self, const std::vector<VarValue>& arguments)
{
  if (arguments.size() < 2) {
    throw std::runtime_error("PushActorAway requires at least 2 arguments");
  }
  const auto from = GetFormPtr<MpObjectReference>(self);
  const auto pushed = GetFormPtr<MpActor>(arguments[0]);
  if (from && pushed && !pushed->IsDead()) {
    const auto args = SpSnippetFunctionGen::SerializeArguments(
      arguments, pushed->GetParent(), pushed);
    (void)SpSnippet(GetName(), "PushActorAway", args, from->GetFormId())
      .Execute(pushed, SpSnippetMode::kNoReturnResult);
  }
  return VarValue::None();
}

VarValue PapyrusObjectReference::PlaceAtMe(
  VarValue self, const std::vector<VarValue>& arguments)
{
  return PlaceAtMeBeforeShown(self, arguments, nullptr);
}

VarValue PapyrusObjectReference::PlaceAtMeBeforeShown(
  VarValue self, const std::vector<VarValue>& arguments,
  const std::function<void(MpObjectReference&)>& beforeShown)
{
  auto selfRefr = GetFormPtr<MpObjectReference>(self);

  // THORNSWOOD (Thornswood #8406). Each time nothing is placed, the log says
  // why; a caller (MpActor::DropItem) points to these lines.
  if (!selfRefr || arguments.size() < 4) {
    spdlog::warn("PapyrusObjectReference::PlaceAtMe - placed nothing: {}",
                 selfRefr ? "fewer than 4 arguments"
                          : "no reference to place at");
    return VarValue::None();
  }

  auto akFormToPlace = GetRecordPtr(arguments[0]);
  int aiCount = static_cast<int>(arguments[1].CastToInt());
  bool abForcePersist = static_cast<bool>(arguments[2].CastToBool());
  bool abInitiallyDisabled = static_cast<bool>(arguments[3].CastToBool());

  if (!akFormToPlace.rec) {
    spdlog::warn("PapyrusObjectReference::PlaceAtMe - placed nothing at "
                 "{:#x}: the form to place has no record",
                 selfRefr->GetFormId());
    return VarValue::None();
  }

  // THORNSWOOD (Thornswood #8582). An explosion is set off, not placed: the
  // server deals what it does to what it reaches and every client near sees
  // it (Explosions::Detonate). TrapOilPool sets its burning oil off this way.
  // The game's PlaceAtMe returns the explosion's reference, which nothing in
  // the game's scripts keeps; none is made here.
  if (akFormToPlace.rec->GetType() == espm::EXPL::kType) {
    const uint32_t explosionId =
      akFormToPlace.ToGlobalId(akFormToPlace.rec->GetId());
    auto worldState = selfRefr->GetParent();
    const uint32_t selfId = selfRefr->GetFormId();
    for (int i = 0; i < std::max(aiCount, 1); ++i) {
      // Scripts the explosion wakes may delete the reference it went off at.
      const auto held = worldState
        ? worldState->LookupFormById(selfId)
        : std::shared_ptr<MpForm>();
      if (held.get() != selfRefr) {
        break;
      }
      Explosions::Detonate(*selfRefr, explosionId, selfRefr->GetActorCause(),
                           /*tellClients=*/true);
    }
    return VarValue::None();
  }

  auto baseId = akFormToPlace.ToGlobalId(akFormToPlace.rec->GetId());

  float angleZDegrees = selfRefr->GetAngle().z;
  float angleZRadians = angleZDegrees; // TODO: fix Degrees/radians mismatch
  // TODO: support angleX, angleY
  LocationalData locationalData = { selfRefr->GetPos(),
                                    { 0, 0, angleZRadians },
                                    selfRefr->GetCellOrWorld() };
  FormCallbacks callbacks = selfRefr->GetCallbacks();
  std::string type = akFormToPlace.rec->GetType().ToString();

  std::unique_ptr<MpObjectReference> newRefr;

  const bool placesActor = akFormToPlace.rec->GetType() == "NPC_";
  const auto selfActor = selfRefr->AsActor();
  // Thornswood #9920: everybody's base is the same record, so placing it at
  // a person copies that person.
  constexpr uint32_t kPersonBase = 0x7;
  const bool copiesPerson = placesActor && baseId <= kPersonBase &&
    selfActor && selfActor->IsCreatedAsPlayer();
  if (placesActor) {
    auto actor = new MpActor(locationalData, callbacks,
                             copiesPerson ? MpActor::kPersonCopyBase : baseId);
    newRefr.reset(actor);
    actor->SetSpawnPoint(locationalData);
    // Thornswood #9889: a copy of a leveled NPC is the NPC it became, not a
    // new draw from its list.
    if (copiesPerson) {
      actor->CopyPerson(*selfActor);
    } else if (selfActor && selfActor->GetBaseId() == baseId) {
      actor->SetTemplateChain(selfActor->GetTemplateChain());
    }
  } else {
    newRefr.reset(
      new MpObjectReference(locationalData, callbacks, baseId, type));
  }

  auto worldState = selfRefr->GetParent();
  auto newRefrId = worldState->GenerateFormId();
  worldState->AddForm(std::move(newRefr), newRefrId);

  auto& refr = worldState->GetFormAt<MpObjectReference>(newRefrId);
  if (beforeShown) {
    beforeShown(refr);
  }
  // Thornswood #9889: an actor an effect's script places is that effect's,
  // and the gamemode gives it to whoever cast it before anybody sees it.
  if (const auto effect =
        placesActor && compatibilityPolicy && self.HasMetaStackId()
        ? compatibilityPolicy->FindRunningEffect(self.GetMetaStackId())
        : nullptr) {
    EffectPlacedActorEvent(newRefrId, effect->GetCasterId(),
                           effect->GetTargetId(), effect->GetBaseEffectId(),
                           effect->GetDuration())
      .Fire(worldState);
    if (worldState->LookupFormById(newRefrId).get() != &refr) {
      return VarValue::None(); // A listener took it out of the world.
    }
  }
  refr.ForceSubscriptionsUpdate();

  if (abInitiallyDisabled) {
    refr.Disable();
  }
  return VarValue(std::make_shared<MpFormGameObject>(&refr));
}

VarValue PapyrusObjectReference::HasEffectKeyword(
  VarValue self, const std::vector<VarValue>& arguments)
{
  if (arguments.empty()) {
    throw std::runtime_error("HasEffectKeyword requires one argument");
  }
  const auto refr = GetFormPtr<MpObjectReference>(self);
  const auto actor = refr ? refr->AsActor() : nullptr;
  const auto keyword = GetRecordPtr(arguments[0]);
  return VarValue(actor && keyword.rec &&
                  ActiveEffects::HasKeyword(
                    *actor, keyword.ToGlobalId(keyword.rec->GetId())));
}

VarValue PapyrusObjectReference::DropObject(
  VarValue self, const std::vector<VarValue>& arguments)
{
  // Somebody's spell takes nothing out of another's pack: Enfeeble has the
  // weapon out of the hands, and whoever's it is still has it.
  return VarValue::None();
}

VarValue PapyrusObjectReference::PlaceActorAtMe(
  VarValue self, const std::vector<VarValue>& arguments)
{
  if (arguments.empty()) {
    throw std::runtime_error("PlaceActorAtMe requires at least one argument");
  }
  // The level (arguments[1]) says how hard an NPC a leveled base may draw
  // for its zone. The server draws a base's NPC one way for every actor
  // (MpActor::EnsureTemplateChainEvaluated), so neither is read.
  constexpr uint32_t kPersonBase = 0x7;
  const auto base = GetRecordPtr(arguments[0]);
  const uint32_t baseId = base.rec ? base.ToGlobalId(base.rec->GetId()) : 0;
  const auto selfRefr = GetFormPtr<MpObjectReference>(self);
  const auto selfActor = selfRefr ? selfRefr->AsActor() : nullptr;
  const bool isNpc = base.rec && base.rec->GetType() == "NPC_";
  // The base everybody shares says who to copy only when it is placed at
  // them, as Odin's Simulacrum does (Thornswood #9920).
  if (!isNpc ||
      (baseId <= kPersonBase &&
       !(selfActor && selfActor->IsCreatedAsPlayer()))) {
    spdlog::warn("PapyrusObjectReference::PlaceActorAtMe - placed nothing at "
                 "{:#x}: {:#x} is {}",
                 selfRefr ? selfRefr->GetFormId() : 0, baseId,
                 isNpc ? "a person's base, and nobody is there to copy"
                       : "no NPC");
    return VarValue::None();
  }
  return PlaceAtMe(
    self, { arguments[0], VarValue(1), VarValue(false), VarValue(false) });
}

VarValue PapyrusObjectReference::GetAngleX(
  VarValue self, const std::vector<VarValue>& arguments)
{
  const auto selfRefr = GetFormPtr<MpObjectReference>(self);
  return VarValue(selfRefr ? selfRefr->GetAngle().x : 0.f);
}

VarValue PapyrusObjectReference::GetAngleY(
  VarValue self, const std::vector<VarValue>& arguments)
{
  const auto selfRefr = GetFormPtr<MpObjectReference>(self);
  return VarValue(selfRefr ? selfRefr->GetAngle().y : 0.f);
}

VarValue PapyrusObjectReference::GetAngleZ(
  VarValue self, const std::vector<VarValue>& arguments)
{
  const auto selfRefr = GetFormPtr<MpObjectReference>(self);
  return VarValue(selfRefr ? selfRefr->GetAngle().z : 0.f);
}

VarValue PapyrusObjectReference::SetAngle(
  VarValue self, const std::vector<VarValue>& arguments)
{
  auto selfRefr = GetFormPtr<MpObjectReference>(self);
  if (selfRefr && arguments.size() >= 3) {
    const auto before = selfRefr->GetAngle();
    selfRefr->SetAngle(
      { static_cast<float>(static_cast<double>(arguments[0].CastToFloat())),
        static_cast<float>(static_cast<double>(arguments[1].CastToFloat())),
        static_cast<float>(static_cast<double>(arguments[2].CastToFloat())) });
    if (before != selfRefr->GetAngle()) {
      selfRefr->SendPlacedTransform();
    }
  }
  return VarValue::None();
}

VarValue PapyrusObjectReference::Enable(VarValue self,
                                        const std::vector<VarValue>& arguments)
{
  auto selfRefr = GetFormPtr<MpObjectReference>(self);
  if (FollowsEnableParent("Enable", selfRefr)) {
    return VarValue::None();
  }
  if (selfRefr) {
    if (selfRefr->IsDisabled()) {
      selfRefr->NoteSwitchedByScript();
    }
    selfRefr->Enable();
  }
  SwitchForPeople(GetName(), "Enable", selfRefr, arguments);
  return VarValue::None();
}

VarValue PapyrusObjectReference::Disable(
  VarValue self, const std::vector<VarValue>& arguments)
{
  auto selfRefr = GetFormPtr<MpObjectReference>(self);
  if (FollowsEnableParent("Disable", selfRefr)) {
    return VarValue::None();
  }
  if (selfRefr) {
    if (!selfRefr->IsDisabled()) {
      selfRefr->NoteSwitchedByScript();
    }
    selfRefr->Disable();
  }
  SwitchForPeople(GetName(), "Disable", selfRefr, arguments);
  return VarValue::None();
}

VarValue PapyrusObjectReference::Delete(VarValue self,
                                        const std::vector<VarValue>& arguments)
{
  auto selfRefr = GetFormPtr<MpObjectReference>(self);
  if (selfRefr) {
    selfRefr->Delete();
  }
  return VarValue::None();
}

VarValue PapyrusObjectReference::BlockActivation(
  VarValue self, const std::vector<VarValue>& arguments)
{
  if (arguments.size() < 1) {
    throw std::runtime_error("BlockActivation requires at least one argument");
  }
  bool block = static_cast<bool>(arguments[0].CastToBool());

  auto selfRefr = GetFormPtr<MpObjectReference>(self);
  if (selfRefr) {
    selfRefr->SetActivationBlocked(block);
  }
  return VarValue::None();
}

VarValue PapyrusObjectReference::IsActivationBlocked(
  VarValue self, const std::vector<VarValue>& arguments)
{
  auto selfRefr = GetFormPtr<MpObjectReference>(self);
  return VarValue(selfRefr && selfRefr->IsActivationBlocked());
}

VarValue PapyrusObjectReference::Activate(
  VarValue self, const std::vector<VarValue>& arguments)
{
  if (auto selfRefr = GetFormPtr<MpObjectReference>(self)) {
    if (arguments.size() < 2) {
      throw std::runtime_error("Activate requires at least two arguments");
    }
    auto akActivator = GetFormPtr<MpObjectReference>(arguments[0]);
    if (!akActivator) {
      spdlog::warn("Activate didn't recognize akActivator");
      // workaround for defaultPillarPuzzlelever script
      akActivator = selfRefr;
    }
    bool abDefaultProcessingOnly =
      static_cast<bool>(arguments[1].CastToBool());
    selfRefr->Activate(*akActivator, abDefaultProcessingOnly);
  }
  return VarValue::None();
}

VarValue PapyrusObjectReference::GetPositionX(
  VarValue self, const std::vector<VarValue>& arguments)
{
  if (auto selfRefr = GetFormPtr<MpObjectReference>(self)) {
    return VarValue(selfRefr->GetPos().x);
  }
  return VarValue::None();
}

VarValue PapyrusObjectReference::GetPositionY(
  VarValue self, const std::vector<VarValue>& arguments)
{
  if (auto selfRefr = GetFormPtr<MpObjectReference>(self)) {
    return VarValue(selfRefr->GetPos().y);
  }
  return VarValue::None();
}

VarValue PapyrusObjectReference::GetPositionZ(
  VarValue self, const std::vector<VarValue>& arguments)
{
  if (auto selfRefr = GetFormPtr<MpObjectReference>(self)) {
    return VarValue(selfRefr->GetPos().z);
  }
  return VarValue::None();
}

VarValue PapyrusObjectReference::SetPosition(
  VarValue self, const std::vector<VarValue>& arguments)
{
  if (auto selfRefr = GetFormPtr<MpObjectReference>(self)) {
    if (arguments.size() < 3) {
      throw std::runtime_error(
        "SetPosition requires at least three arguments");
    }
    // TODO: Add movement/position changing sync for ingame objects and remove
    // workaround below. Don't forget that SetPosition has fading effect. Also
    // note that this change is global. So players should get new position on
    // entering area or even outside of it
    selfRefr->SetPosAndAngleSilent(
      NiPoint3(
        static_cast<float>(static_cast<double>(arguments[0].CastToFloat())),
        static_cast<float>(static_cast<double>(arguments[1].CastToFloat())),
        static_cast<float>(static_cast<double>(arguments[2].CastToFloat()))),
      selfRefr->GetAngle());
    selfRefr->ForceSubscriptionsUpdate();
    auto funcName = "SetPosition";
    auto serializedArgs = SpSnippetFunctionGen::SerializeArguments(
      arguments, selfRefr->GetParent());
    for (auto listener : selfRefr->GetActorListeners()) {
      SpSnippet(GetName(), funcName, serializedArgs, selfRefr->GetFormId())
        .Execute(listener, SpSnippetMode::kNoReturnResult);
    }
  }
  return VarValue::None();
}

VarValue PapyrusObjectReference::GetBaseObject(
  VarValue self, const std::vector<VarValue>& arguments)
{
  if (auto selfRefr = GetFormPtr<MpObjectReference>(self)) {
    auto baseId = selfRefr->GetBaseId();
    if (baseId) {
      if (auto worldState = selfRefr->GetParent()) {
        auto& espm = worldState->GetEspm();
        auto lookupRes = espm.GetBrowser().LookupById(baseId);
        if (lookupRes.rec) {
          return VarValue(std::make_shared<EspmGameObject>(lookupRes));
        }
      }
    }
  }
  return VarValue::None();
}

VarValue PapyrusObjectReference::PlayAnimation(
  VarValue self, const std::vector<VarValue>& arguments)
{
  if (auto selfRefr = GetFormPtr<MpObjectReference>(self)) {
    if (arguments.size() < 1) {
      throw std::runtime_error("PlayAnimation requires at least 1 argument");
    }
    const char* animation = static_cast<const char*>(arguments[0]);
    selfRefr->SetLastAnimation(animation);

    auto funcName = "PlayAnimation";
    auto serializedArgs = SpSnippetFunctionGen::SerializeArguments(
      arguments, selfRefr->GetParent());
    for (auto listener : selfRefr->GetActorListeners()) {
      SpSnippet(GetName(), funcName, serializedArgs, selfRefr->GetFormId())
        .Execute(listener, SpSnippetMode::kNoReturnResult);
    }
  }
  return VarValue::None();
}

VarValue PapyrusObjectReference::PlayAnimationAndWait(
  VarValue self, const std::vector<VarValue>& arguments)
{
  if (auto selfRefr = GetFormPtr<MpObjectReference>(self)) {
    if (arguments.size() < 1) {
      throw std::runtime_error("PlayAnimation requires at least 2 arguments");
    }

    const char* animation = static_cast<const char*>(arguments[0]);
    selfRefr->SetLastAnimation(animation);

    auto funcName = "PlayAnimationAndWait";
    auto serializedArgs = SpSnippetFunctionGen::SerializeArguments(
      arguments, selfRefr->GetParent());

    std::vector<Viet::Promise<VarValue>> promises;

    for (auto listener : selfRefr->GetActorListeners()) {
      auto promise =
        SpSnippet(GetName(), funcName, serializedArgs, selfRefr->GetFormId())
          .Execute(listener, SpSnippetMode::kReturnResult);
      promises.push_back(promise);
    }

    if (promises.empty()) {
      // No listeners found
      return VarValue::None();
    }

    // Add 15 seconds timeout (protection against script freeze by user)
    // Code based on PapyrusUtility::Wait implementation
    auto time = Viet::TimeUtils::To<std::chrono::milliseconds>(15.f);
    auto timerPromise = selfRefr->GetParent()->SetTimer(time);
    auto resultPromise = Viet::Promise<VarValue>();
    timerPromise
      .Then([resultPromise](Viet::Void) {
        resultPromise.Resolve(VarValue::None());
      })
      .Catch([resultPromise](const char* e) { resultPromise.Reject(e); });
    promises.push_back(resultPromise);

    return VarValue(Viet::Promise<VarValue>::Any(promises));
  }
  return VarValue::None();
}

VarValue PapyrusObjectReference::PlayGamebryoAnimation(
  VarValue self, const std::vector<VarValue>& arguments)
{
  if (auto selfRefr = GetFormPtr<MpObjectReference>(self)) {
    if (arguments.size() < 3) {
      throw std::runtime_error(
        "PlayGamebryoAnimation requires at least 3 arguments");
    }
    auto funcName = "PlayGamebryoAnimation";
    auto serializedArgs = SpSnippetFunctionGen::SerializeArguments(
      arguments, selfRefr->GetParent());
    for (auto listener : selfRefr->GetActorListeners()) {
      SpSnippet(GetName(), funcName, serializedArgs, selfRefr->GetFormId())
        .Execute(listener, SpSnippetMode::kNoReturnResult);
    }
  }
  return VarValue::None();
}

VarValue PapyrusObjectReference::MoveTo(VarValue self,
                                        const std::vector<VarValue>& arguments)
{
  if (arguments.size() < 1) {
    return VarValue::None();
  }
  auto* _thisObjectReference = GetFormPtr<MpObjectReference>(self);
  const auto* objectReference = GetFormPtr<MpObjectReference>(arguments[0]);
  auto* _thisActor = GetFormPtr<MpActor>(self);

  if (!_thisObjectReference) {
    return VarValue::None();
  }

  if (!objectReference) {
    spdlog::error("MoveTo - target object reference was nullptr");
    return VarValue::None();
  }

  const float xOffset = static_cast<float>(
                static_cast<double>(arguments[1].CastToFloat())),
              yOffset = static_cast<float>(
                static_cast<double>(arguments[2].CastToFloat())),
              zOffset = static_cast<float>(
                static_cast<double>(arguments[3].CastToFloat()));
  const bool matchRotation = static_cast<bool>(arguments[4].CastToBool());
  NiPoint3 dest = objectReference->GetPos();
  dest.x += xOffset;
  dest.y += yOffset;
  dest.z += zOffset;
  const NiPoint3 rotation = matchRotation ? objectReference->GetAngle()
                                          : _thisObjectReference->GetAngle();
  LocationalData data{ dest, rotation, objectReference->GetCellOrWorld() };
  if (_thisActor) {
    _thisActor->Teleport(data);
  } else {
    _thisObjectReference->SetCellOrWorld(objectReference->GetCellOrWorld());
    _thisObjectReference->SetAngle(rotation);
    _thisObjectReference->SetPos(dest);
    _thisObjectReference->SendPlacedTransform();
  }
  return VarValue::None();
}

VarValue PapyrusObjectReference::SetOpen(
  VarValue self, const std::vector<VarValue>& arguments)
{
  if (arguments.size() < 1) {
    spdlog::error("SetOpen: not enough arguments");
    return VarValue::None();
  }
  auto* _thisObjectReference = GetFormPtr<MpObjectReference>(self);
  if (!_thisObjectReference) {
    spdlog::error("SetOpen: self is not a reference");
    return VarValue::None();
  }

  if (_thisObjectReference->GetBaseType() != "DOOR") {
    spdlog::error("SetOpen: self is not a door");
    return VarValue::None();
  }

  _thisObjectReference->SetOpen(static_cast<bool>(arguments[0].CastToBool()));
  return VarValue::None();
}

VarValue PapyrusObjectReference::Is3DLoaded(VarValue,
                                            const std::vector<VarValue>&)
{
  // stub
  return VarValue(true);
}

namespace LinkedRefUtils {
// The reference this one links to under the keyword (none: the link with no
// keyword). A linked reference the server cannot hold is no object to the
// script, as GetLinkedRef gives for one that is not there, instead of an
// exception that stops the script half way (Thornswood #8582). One placed
// initially disabled, or a marker or a wall, is held now: a script asked for
// it, so the server makes it (Thornswood #8917).
static MpObjectReference* Find(MpObjectReference& refr,
                               const VarValue& keyword)
{
  auto worldState = refr.GetParent();
  if (!worldState || !worldState->HasEspm()) {
    return nullptr;
  }
  uint32_t keywordId = 0;
  if (keyword != VarValue::None()) {
    const auto& keywordRec = GetRecordPtr(keyword);
    if (!keywordRec.rec) {
      return nullptr;
    }
    keywordId = keywordRec.ToGlobalId(keywordRec.rec->GetId());
  }
  const auto record =
    worldState->GetEspm().GetBrowser().LookupById(refr.GetFormId());
  // An actor's placed record is an ACHR, and links the same way: a dungeon's
  // enemy names the counter its death adds to in its links (Thornswood #9953).
  const bool isPlaced = record.rec &&
    (record.rec->GetType() == espm::REFR::kType ||
     record.rec->GetType() == espm::ACHR::kType);
  if (!isPlaced) {
    return nullptr;
  }
  const auto placed = reinterpret_cast<const espm::REFR*>(record.rec);
  for (const auto& [linkKeyword, linkedRef] :
       placed->GetData(worldState->GetEspmCache()).linkedRefs) {
    const uint32_t globalKeyword =
      linkKeyword ? record.ToGlobalId(linkKeyword) : 0;
    if (globalKeyword == keywordId && linkedRef) {
      const auto form =
        worldState->LookupFormForScript(record.ToGlobalId(linkedRef));
      return form ? form->AsObjectReference() : nullptr;
    }
  }
  return nullptr;
}

static VarValue GetLinkedRef(VarValue self,
                             const VarValue& keyword = VarValue::None())
{
  if (auto selfRefr = GetFormPtr<MpObjectReference>(self)) {
    if (auto linkedRef = Find(*selfRefr, keyword)) {
      return VarValue(std::make_shared<MpFormGameObject>(linkedRef));
    }
  }
  return VarValue::None();
}
}

VarValue PapyrusObjectReference::GetLinkedRef(
  VarValue self, const std::vector<VarValue>& arguments)
{
  // https://ck.uesp.net/wiki/GetLinkedRef_-_ObjectReference
  return LinkedRefUtils::GetLinkedRef(
    self, arguments.empty() ? VarValue::None() : arguments[0]);
}

VarValue PapyrusObjectReference::GetNthLinkedRef(
  VarValue self, const std::vector<VarValue>& arguments)
{
  if (arguments.empty()) {
    spdlog::error("GetNthLinkedRef - expected at least 1 argument");
    return VarValue::None();
  }
  int n = static_cast<int>(arguments[0]);
  if (n < 0) {
    return VarValue::None();
  }

  VarValue cursor = self;
  for (int i = 0; i < n; ++i) {
    cursor = LinkedRefUtils::GetLinkedRef(cursor);
  }
  return cursor;
}

VarValue PapyrusObjectReference::GetParentCell(VarValue self,
                                               const std::vector<VarValue>&)
{
  if (auto selfRefr = GetFormPtr<MpObjectReference>(self)) {
    auto cellOrWorld =
      selfRefr->GetCellOrWorld().ToFormId(selfRefr->GetParent()->espmFiles);
    auto lookupRes =
      selfRefr->GetParent()->GetEspm().GetBrowser().LookupById(cellOrWorld);
    if (lookupRes.rec == nullptr) {
      spdlog::warn("GetParentCell - nullptr cell/world found");
    } else if (lookupRes.rec->GetType() == espm::WRLD::kType) {
      // TODO: support. at least you can use WRLD + x/y to find exterior cell
      spdlog::warn(
        "GetParentCell - exterior cells are not supported at this moment");
    } else if (lookupRes.rec->GetType() == espm::CELL::kType) {
      return VarValue(std::make_shared<EspmGameObject>(lookupRes));
    } else {
      spdlog::warn("GetParentCell - bad record type {}",
                   lookupRes.rec->GetType().ToString());
    }
  }
  return VarValue::None();
}

VarValue PapyrusObjectReference::GetOpenState(VarValue self,
                                              const std::vector<VarValue>&)
{
  if (auto selfRefr = GetFormPtr<MpObjectReference>(self)) {
    if (selfRefr->GetBaseType() == "DOOR") {
      return selfRefr->IsOpen() ? VarValue(1) : VarValue(3);
    }
  }
  return VarValue(0);
}

// THORNSWOOD (Thornswood #9062). Lock(abLock = true, abAsOwner = false):
// shuts or opens the reference's lock for everybody. abAsOwner is the
// game's way to keep the owner's crime out of it; the server has no lock
// crime, so it changes nothing here.
VarValue PapyrusObjectReference::Lock(VarValue self,
                                      const std::vector<VarValue>& arguments)
{
  if (auto selfRefr = GetFormPtr<MpObjectReference>(self)) {
    const bool lock =
      arguments.empty() ? true : static_cast<bool>(arguments[0].CastToBool());
    selfRefr->SetLocked(lock);
  }
  return VarValue::None();
}

VarValue PapyrusObjectReference::IsLocked(VarValue self,
                                          const std::vector<VarValue>&)
{
  if (auto selfRefr = GetFormPtr<MpObjectReference>(self)) {
    return VarValue(selfRefr->IsLocked());
  }
  return VarValue(false);
}

VarValue PapyrusObjectReference::GetLockLevel(VarValue self,
                                              const std::vector<VarValue>&)
{
  if (auto selfRefr = GetFormPtr<MpObjectReference>(self)) {
    return VarValue(static_cast<int32_t>(selfRefr->GetLockLevel()));
  }
  return VarValue(0);
}

VarValue PapyrusObjectReference::SetLockLevel(
  VarValue self, const std::vector<VarValue>& arguments)
{
  if (arguments.empty()) {
    spdlog::error("SetLockLevel: not enough arguments");
    return VarValue::None();
  }
  if (auto selfRefr = GetFormPtr<MpObjectReference>(self)) {
    selfRefr->SetLockLevel(
      static_cast<int32_t>(static_cast<int>(arguments[0])));
  }
  return VarValue::None();
}

// THORNSWOOD (Thornswood #9022). A pressure plate's script counts what
// stands on it (dunSerpentsBluffPressurePlate, once a second).
VarValue PapyrusObjectReference::GetTriggerObjectCount(
  VarValue self, const std::vector<VarValue>&)
{
  if (auto selfRefr = GetFormPtr<MpObjectReference>(self)) {
    return VarValue(selfRefr->GetTriggerObjectCount());
  }
  return VarValue(0);
}

namespace {
// The encounter zone a placed reference is in: its own, its cell's or its
// worldspace's. 0 for none.
uint32_t EncounterZoneOf(MpObjectReference& refr)
{
  auto worldState = refr.GetParent();
  auto& browser = worldState->GetEspm().GetBrowser();
  auto& cache = worldState->GetEspmCache();
  const auto placed = browser.LookupById(refr.GetFormId());
  if (const auto record = espm::Convert<espm::REFR>(placed.rec)) {
    if (const auto zone = record->GetData(cache).encounterZoneId) {
      return placed.ToGlobalId(zone);
    }
    const auto cellGroup = espm::GetCellGroup(browser, placed.rec);
    uint32_t cellId = 0;
    if (cellGroup && cellGroup->GetParentCELL(cellId)) {
      const auto cell = browser.LookupById(placed.ToGlobalId(cellId));
      if (const auto cellRecord = espm::Convert<espm::CELL>(cell.rec)) {
        if (const auto zone = cellRecord->GetData(cache).encounterZoneId) {
          return cell.ToGlobalId(zone);
        }
      }
    }
  }
  const auto place =
    browser.LookupById(refr.GetCellOrWorld().ToFormId(worldState->espmFiles));
  uint32_t zone = 0;
  if (const auto cell = espm::Convert<espm::CELL>(place.rec)) {
    zone = cell->GetData(cache).encounterZoneId;
  } else if (const auto world = espm::Convert<espm::WRLD>(place.rec)) {
    zone = world->GetData(cache).encounterZoneId;
  }
  return zone ? place.ToGlobalId(zone) : 0;
}
}

// THORNSWOOD (Thornswood #8493). CalculateEncounterLevel(aiDifficulty = 4):
// the level a trap here is of. The game takes the person's level, holds it
// to the encounter zone's lowest and highest, and multiplies it by the
// difficulty's setting (0 easy, 1 medium, 2 hard, 3 very hard, 4 none). A
// person stays at level 1 here (PerkEntryPoints.cpp, GetLevel).
VarValue PapyrusObjectReference::CalculateEncounterLevel(
  VarValue self, const std::vector<VarValue>& arguments)
{
  constexpr int kPersonLevel = 1;
  int level = kPersonLevel;
  const auto selfRefr = GetFormPtr<MpObjectReference>(self);
  if (!selfRefr || !selfRefr->GetParent()->HasEspm()) {
    return VarValue(level);
  }
  const auto worldState = selfRefr->GetParent();
  const auto zone =
    espm::Convert<espm::ECZN>(worldState->GetEspm()
                                .GetBrowser()
                                .LookupById(EncounterZoneOf(*selfRefr))
                                .rec);
  if (zone) {
    const auto data = zone->GetData(worldState->GetEspmCache());
    level = std::max<int>(level, data.minLevel);
    if (data.maxLevel > 0) {
      level = std::min<int>(level, data.maxLevel);
    }
  }

  constexpr std::array<std::pair<const char*, float>, 4> kMultipliers = {
    { { "fLeveledActorMultEasy", 0.33f },
      { "fLeveledActorMultMedium", 0.67f },
      { "fLeveledActorMultHard", 1.f },
      { "fLeveledActorMultVeryHard", 1.25f } }
  };
  const int difficulty =
    arguments.empty() ? 4 : static_cast<int>(arguments[0]);
  float multiplier = 1.f;
  if (difficulty >= 0 && difficulty < static_cast<int>(kMultipliers.size())) {
    const auto& [name, gameDefault] = kMultipliers[difficulty];
    multiplier = worldState->GetGameSetting(name, gameDefault);
  }
  return VarValue(std::max(1, static_cast<int>(level * multiplier)));
}

// THORNSWOOD (Thornswood #8991). A trap's TrapHitBase answers
// OnTrapHitStart with akTarget.ProcessTrapHit(self, damage, pushback, ...),
// and that is the only way a trap hurts anybody. The server had no such
// function, so the call did nothing. The target loses afDamage health, asked
// of the gamemode first as every other loss of health is
// (MpActor::DamageActorValue, NetSetPercentages). The push and the stagger
// are the game's physics on the person's own screen and are not done here.
VarValue PapyrusObjectReference::ProcessTrapHit(
  VarValue self, const std::vector<VarValue>& arguments)
{
  if (arguments.size() < 2) {
    throw std::runtime_error(
      "Papyrus ObjectReference.ProcessTrapHit: wrong argument count");
  }
  auto target = GetFormPtr<MpActor>(self);
  if (!target || target->IsDead()) {
    return VarValue::None();
  }
  const double damage = static_cast<double>(arguments[1]);
  if (damage > 0) {
    target->DamageActorValue(espm::ActorValue::Health,
                             static_cast<float>(damage));
  }
  return VarValue::None();
}

VarValue PapyrusObjectReference::GetAllItemsCount(
  VarValue self, const std::vector<VarValue>& arguments)
{
  if (auto selfRefr = GetFormPtr<MpObjectReference>(self)) {
    return VarValue(
      ScriptCount(selfRefr->GetInventory().GetTotalItemCount()));
  }
  return VarValue(0);
}

VarValue PapyrusObjectReference::IsContainerEmpty(
  VarValue self, const std::vector<VarValue>& arguments)
{
  if (auto selfRefr = GetFormPtr<MpObjectReference>(self)) {
    return VarValue(selfRefr->GetInventory().IsEmpty());
  }
  return VarValue(0);
}

VarValue PapyrusObjectReference::SetDisplayName(
  VarValue self, const std::vector<VarValue>& arguments)
{
  if (auto selfRefr = GetFormPtr<MpObjectReference>(self)) {
    if (arguments.size() < 2) {
      throw std::runtime_error("SetDisplayName requires at least 2 arguments");
    }
    const char* displayName = static_cast<const char*>(arguments[0]);

    selfRefr->SetDisplayName(displayName);

    bool force = static_cast<bool>(arguments[1]);
    std::ignore = force;

    auto funcName = "SetDisplayName";
    auto serializedArgs = SpSnippetFunctionGen::SerializeArguments(
      arguments, selfRefr->GetParent());
    for (auto listener : selfRefr->GetActorListeners()) {
      SpSnippet(GetName(), funcName, serializedArgs, selfRefr->GetFormId())
        .Execute(listener, SpSnippetMode::kNoReturnResult);
    }
  }
  return VarValue::None();
}

VarValue PapyrusObjectReference::GetDistance(
  VarValue self, const std::vector<VarValue>& arguments)
{
  auto from = GetFormPtr<MpObjectReference>(self);
  auto to =
    arguments.empty() ? nullptr : GetFormPtr<MpObjectReference>(arguments[0]);

  // THORNSWOOD (Thornswood #10116). A missing target is out of reach,
  // just like one in a different cell. Returning zero made the lights in
  // Yngol Barrow jump at an absent player on every saved update.
  if (!from || !to || from->GetCellOrWorld() != to->GetCellOrWorld()) {
    return VarValue(1'000'000'000.f);
  }
  return VarValue((to->GetPos() - from->GetPos()).Length());
}

VarValue PapyrusObjectReference::GetTotalItemWeight(
  VarValue self, const std::vector<VarValue>& arguments)
{
  auto selfRefr = GetFormPtr<MpObjectReference>(self);
  if (!selfRefr) {
    return VarValue::None();
  }
  return VarValue(selfRefr->GetTotalItemWeight());
}

VarValue PapyrusObjectReference::GetCurrentScene(
  VarValue self, const std::vector<VarValue>& arguments)
{
  // The server plays no scenes, so nothing is ever in one.
  return VarValue::None();
}

VarValue PapyrusObjectReference::Say(VarValue self,
                                     const std::vector<VarValue>& arguments)
{
  if (arguments.size() < 3) {
    throw std::runtime_error("Say requires 3 arguments");
  }
  if (const auto selfRefr = GetFormPtr<MpObjectReference>(self)) {
    for (auto listener : selfRefr->GetActorListeners()) {
      SpSnippet(GetName(), "Say",
                SpSnippetFunctionGen::SerializeArguments(
                  arguments, selfRefr->GetParent(), listener),
                selfRefr->GetFormId())
        .Execute(listener, SpSnippetMode::kNoReturnResult);
    }
  }
  return VarValue::None();
}

void PapyrusObjectReference::Register(
  VirtualMachine& vm, std::shared_ptr<IPapyrusCompatibilityPolicy> policy)
{
  compatibilityPolicy = policy;

  AddMethod(vm, "IsHarvested", &PapyrusObjectReference::IsHarvested);
  AddMethod(vm, "IsDisabled", &PapyrusObjectReference::IsDisabled);
  AddMethod(vm, "IsEnabled", &PapyrusObjectReference::IsEnabled);
  AddMethod(vm, "IsDeleted", &PapyrusObjectReference::IsDeleted);
  AddMethod(vm, "GetScale", &PapyrusObjectReference::GetScale);
  AddMethod(vm, "SetScale", &PapyrusObjectReference::SetScale);
  AddMethod(vm, "EnableNoWait", &PapyrusObjectReference::EnableNoWait);
  AddMethod(vm, "DisableNoWait", &PapyrusObjectReference::DisableNoWait);
  AddMethod(vm, "AddItem", &PapyrusObjectReference::AddItem);
  AddMethod(vm, "RemoveItem", &PapyrusObjectReference::RemoveItem);
  AddMethod(vm, "RemoveAllItems", &PapyrusObjectReference::RemoveAllItems);
  AddMethod(vm, "GetItemCount", &PapyrusObjectReference::GetItemCount);
  AddMethod(vm, "GetAnimationVariableBool",
            &PapyrusObjectReference::GetAnimationVariableBool);
  AddMethod(vm, "PushActorAway", &PapyrusObjectReference::PushActorAway);
  AddMethod(vm, "PlaceAtMe", &PapyrusObjectReference::PlaceAtMe);
  AddMethod(vm, "HasEffectKeyword", &PapyrusObjectReference::HasEffectKeyword);
  AddMethod(vm, "DropObject", &PapyrusObjectReference::DropObject);
  AddMethod(vm, "PlaceActorAtMe", &PapyrusObjectReference::PlaceActorAtMe);
  AddMethod(vm, "GetAngleX", &PapyrusObjectReference::GetAngleX);
  AddMethod(vm, "GetAngleY", &PapyrusObjectReference::GetAngleY);
  AddMethod(vm, "GetAngleZ", &PapyrusObjectReference::GetAngleZ);
  AddMethod(vm, "SetAngle", &PapyrusObjectReference::SetAngle);
  AddMethod(vm, "Enable", &PapyrusObjectReference::Enable);
  AddMethod(vm, "Disable", &PapyrusObjectReference::Disable);
  AddMethod(vm, "Delete", &PapyrusObjectReference::Delete);
  AddMethod(vm, "BlockActivation", &PapyrusObjectReference::BlockActivation);
  AddMethod(vm, "IsActivationBlocked",
            &PapyrusObjectReference::IsActivationBlocked);
  AddMethod(vm, "Activate", &PapyrusObjectReference::Activate);
  AddMethod(vm, "GetPositionX", &PapyrusObjectReference::GetPositionX);
  AddMethod(vm, "GetPositionY", &PapyrusObjectReference::GetPositionY);
  AddMethod(vm, "GetPositionZ", &PapyrusObjectReference::GetPositionZ);
  AddMethod(vm, "SetPosition", &PapyrusObjectReference::SetPosition);
  AddMethod(vm, "GetBaseObject", &PapyrusObjectReference::GetBaseObject);
  AddMethod(vm, "PlayAnimation", &PapyrusObjectReference::PlayAnimation);
  AddMethod(vm, "PlayAnimationAndWait",
            &PapyrusObjectReference::PlayAnimationAndWait);
  AddMethod(vm, "PlayGamebryoAnimation",
            &PapyrusObjectReference::PlayGamebryoAnimation);
  AddMethod(vm, "MoveTo", &PapyrusObjectReference::MoveTo);
  AddMethod(vm, "SetOpen", &PapyrusObjectReference::SetOpen);
  AddMethod(vm, "Is3DLoaded", &PapyrusObjectReference::Is3DLoaded);
  AddMethod(vm, "GetLinkedRef", &PapyrusObjectReference::GetLinkedRef);
  AddMethod(vm, "GetNthLinkedRef", &PapyrusObjectReference::GetNthLinkedRef);
  AddMethod(vm, "GetParentCell", &PapyrusObjectReference::GetParentCell);
  AddMethod(vm, "GetOpenState", &PapyrusObjectReference::GetOpenState);
  AddMethod(vm, "Lock", &PapyrusObjectReference::Lock);
  AddMethod(vm, "IsLocked", &PapyrusObjectReference::IsLocked);
  AddMethod(vm, "GetLockLevel", &PapyrusObjectReference::GetLockLevel);
  AddMethod(vm, "SetLockLevel", &PapyrusObjectReference::SetLockLevel);
  AddMethod(vm, "ProcessTrapHit", &PapyrusObjectReference::ProcessTrapHit);
  AddMethod(vm, "CalculateEncounterLevel",
            &PapyrusObjectReference::CalculateEncounterLevel);
  AddMethod(vm, "GetTriggerObjectCount",
            &PapyrusObjectReference::GetTriggerObjectCount);
  AddMethod(vm, "GetAllItemsCount", &PapyrusObjectReference::GetAllItemsCount);
  AddMethod(vm, "IsContainerEmpty", &PapyrusObjectReference::IsContainerEmpty);
  AddMethod(vm, "SetDisplayName", &PapyrusObjectReference::SetDisplayName);
  AddMethod(vm, "GetDistance", &PapyrusObjectReference::GetDistance);
  AddMethod(vm, "GetCurrentScene", &PapyrusObjectReference::GetCurrentScene);
  AddMethod(vm, "Say", &PapyrusObjectReference::Say);
  AddMethod(vm, "GetTotalItemWeight",
            &PapyrusObjectReference::GetTotalItemWeight);
  AddMethod(vm, "DamageObject", &PapyrusObjectReference::DamageObject);
  AddMethod(vm, "ClearDestruction", &PapyrusObjectReference::ClearDestruction);
  AddMethod(vm, "GetCurrentDestructionStage",
            &PapyrusObjectReference::GetCurrentDestructionStage);
  AddMethod(vm, "SetActorCause", &PapyrusObjectReference::SetActorCause);
  AddMethod(vm, "GetActorCause", &PapyrusObjectReference::GetActorCause);
  AddMethod(vm, "EnableLinkChain", &PapyrusObjectReference::EnableLinkChain);
  AddMethod(vm, "DisableLinkChain",
            &PapyrusObjectReference::DisableLinkChain);
  AddMethod(vm, "Reset", &PapyrusObjectReference::Reset);
}

VarValue PapyrusObjectReference::DamageObject(
  VarValue self, const std::vector<VarValue>& arguments)
{
  auto selfRefr = GetFormPtr<MpObjectReference>(self);
  if (selfRefr && arguments.size() >= 1) {
    selfRefr->DamageObject(
      static_cast<float>(static_cast<double>(arguments[0].CastToFloat())),
      Destruction::DamageKind::Script);
  }
  return VarValue::None();
}

VarValue PapyrusObjectReference::ClearDestruction(
  VarValue self, const std::vector<VarValue>&)
{
  if (auto selfRefr = GetFormPtr<MpObjectReference>(self)) {
    selfRefr->ClearDestruction();
  }
  return VarValue::None();
}

VarValue PapyrusObjectReference::GetCurrentDestructionStage(
  VarValue self, const std::vector<VarValue>&)
{
  auto selfRefr = GetFormPtr<MpObjectReference>(self);
  return VarValue(selfRefr ? selfRefr->GetDestructionStage() : 0);
}

VarValue PapyrusObjectReference::SetActorCause(
  VarValue self, const std::vector<VarValue>& arguments)
{
  auto selfRefr = GetFormPtr<MpObjectReference>(self);
  if (selfRefr && arguments.size() >= 1) {
    auto actor = GetFormPtr<MpActor>(arguments[0]);
    selfRefr->SetActorCause(actor ? actor->GetFormId() : 0);
  }
  return VarValue::None();
}

VarValue PapyrusObjectReference::GetActorCause(
  VarValue self, const std::vector<VarValue>&)
{
  auto selfRefr = GetFormPtr<MpObjectReference>(self);
  if (!selfRefr || !selfRefr->GetActorCause()) {
    return VarValue::None();
  }
  auto worldState = selfRefr->GetParent();
  const auto form = worldState
    ? worldState->LookupFormById(selfRefr->GetActorCause())
    : std::shared_ptr<MpForm>();
  auto actor = form ? form->AsActor() : nullptr;
  return actor ? VarValue(std::make_shared<MpFormGameObject>(actor))
               : VarValue::None();
}

namespace LinkChainUtils {
// Every reference after this one in its chain of links under the keyword
// (none: the links with no keyword), as the game's EnableLinkChain and
// DisableLinkChain walk it. A link to a reference the server does not hold
// ends the chain, and so does one back to a reference already walked.
static std::vector<MpObjectReference*> Chain(MpObjectReference& start,
                                             const VarValue& keyword)
{
  std::vector<MpObjectReference*> res;
  std::set<uint32_t> walked = { start.GetFormId() };
  for (auto cursor = LinkedRefUtils::Find(start, keyword);
       cursor && walked.insert(cursor->GetFormId()).second;
       cursor = LinkedRefUtils::Find(*cursor, keyword)) {
    res.push_back(cursor);
  }
  return res;
}
}

VarValue PapyrusObjectReference::EnableLinkChain(
  VarValue self, const std::vector<VarValue>& arguments)
{
  auto selfRefr = GetFormPtr<MpObjectReference>(self);
  if (!selfRefr) {
    return VarValue::None();
  }
  const VarValue keyword =
    arguments.empty() ? VarValue::None() : arguments[0];
  for (MpObjectReference* linked : LinkChainUtils::Chain(*selfRefr, keyword)) {
    Enable(linked->ToVarValue(), { VarValue(false) });
  }
  return VarValue::None();
}

VarValue PapyrusObjectReference::DisableLinkChain(
  VarValue self, const std::vector<VarValue>& arguments)
{
  auto selfRefr = GetFormPtr<MpObjectReference>(self);
  if (!selfRefr) {
    return VarValue::None();
  }
  const VarValue keyword =
    arguments.empty() ? VarValue::None() : arguments[0];
  const VarValue fadeOut =
    arguments.size() >= 2 ? arguments[1] : VarValue(false);
  for (MpObjectReference* linked : LinkChainUtils::Chain(*selfRefr, keyword)) {
    Disable(linked->ToVarValue(), { fadeOut });
  }
  return VarValue::None();
}

VarValue PapyrusObjectReference::Reset(VarValue self,
                                       const std::vector<VarValue>& arguments)
{
  auto selfRefr = GetFormPtr<MpObjectReference>(self);
  if (!selfRefr || selfRefr->AsActor()) {
    if (selfRefr) {
      spdlog::warn("Reset {:x} - resetting an actor is not done on the "
                   "server",
                   selfRefr->GetFormId());
    }
    return VarValue::None();
  }
  // Back where its record placed it, or at the target given.
  const auto* target = arguments.empty()
    ? nullptr
    : GetFormPtr<MpObjectReference>(arguments[0]);
  NiPoint3 pos;
  NiPoint3 rot;
  if (target) {
    pos = target->GetPos();
    rot = target->GetAngle();
  } else {
    auto worldState = selfRefr->GetParent();
    if (!worldState || !worldState->HasEspm()) {
      return VarValue::None();
    }
    const auto record =
      worldState->GetEspm().GetBrowser().LookupById(selfRefr->GetFormId());
    const auto refr = espm::Convert<espm::REFR>(record.rec);
    const auto data =
      refr ? refr->GetData(worldState->GetEspmCache()) : espm::REFR::Data();
    if (!data.loc) {
      return VarValue::None();
    }
    constexpr float kRadiansToDegrees = 180.f / 3.14159265358979f;
    pos = { data.loc->pos[0], data.loc->pos[1], data.loc->pos[2] };
    rot = { data.loc->rotRadians[0] * kRadiansToDegrees,
            data.loc->rotRadians[1] * kRadiansToDegrees,
            data.loc->rotRadians[2] * kRadiansToDegrees };
  }
  if (target) {
    selfRefr->SetCellOrWorld(target->GetCellOrWorld());
  }
  selfRefr->SetAngle(rot);
  selfRefr->SetPos(pos);
  selfRefr->SendPlacedTransform();
  return VarValue::None();
}
