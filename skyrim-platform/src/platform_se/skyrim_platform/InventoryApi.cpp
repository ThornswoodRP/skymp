#include "InventoryApi.h"
#include "CallNativeApi.h"
#include "InventoryLoadEpoch.h"
#include "InventoryQueueFence.h"
#include "InventoryRemove.h"
#include "InventoryRename.h"
#include "MadeEnchantment.h"
#include "MadePotion.h"
#include "NullPointerException.h"
#include <algorithm>
#include <cmath>

extern CallNativeApi::NativeCallRequirements g_nativeCallRequirements;

namespace {

Napi::Value ToJsValue(Napi::Env env, RE::ExtraHealth& extra)
{
  auto res = Napi::Object::New(env);
  res.Set("health", Napi::Number::New(env, extra.health));
  res.Set("type", Napi::String::New(env, "Health"));
  return res;
}

Napi::Value ToJsValue(Napi::Env env, RE::ExtraCount& extra)
{
  auto res = Napi::Object::New(env);
  res.Set("count", Napi::Number::New(env, extra.count));
  res.Set("type", Napi::String::New(env, "Count"));
  return res;
}

Napi::Value ToJsValue(Napi::Env env, RE::ExtraEnchantment& extra)
{
  auto res = Napi::Object::New(env);
  res.Set("enchantmentId",
          Napi::Number::New(
            env, (extra.enchantment ? extra.enchantment->formID : 0)));
  res.Set("maxCharge", extra.charge);
  res.Set("type", Napi::String::New(env, "Enchantment"));
  return res;
}

Napi::Value ToJsValue(Napi::Env env, RE::ExtraCharge& extra)
{
  auto res = Napi::Object::New(env);
  res.Set("charge", Napi::Number::New(env, extra.charge));
  res.Set("type", Napi::String::New(env, "Charge"));
  return res;
}

Napi::Value ToJsValue(Napi::Env env, RE::ExtraTextDisplayData& extra)
{
  auto res = Napi::Object::New(env);
  res.Set("name", Napi::String::New(env, extra.displayName.c_str()));
  res.Set("type", Napi::String::New(env, "TextDisplayData"));
  return res;
}

Napi::Value ToJsValue(Napi::Env env, RE::ExtraSoul& extra)
{
  auto res = Napi::Object::New(env);
  res.Set("soul", Napi::Number::New(env, static_cast<int>(extra.GetType())));
  res.Set("type", Napi::String::New(env, "Soul"));
  return res;
}

Napi::Value ToJsValue(Napi::Env env, RE::ExtraPoison& extra)
{
  auto res = Napi::Object::New(env);
  res.Set("poisonId",
          Napi::Number::New(env, (extra.poison ? extra.poison->formID : 0)));
  res.Set(
    "count",
    Napi::Number::New(env, (reinterpret_cast<RE::ExtraPoison&>(extra).count)));
  res.Set("type", Napi::String::New(env, "Poison"));
  return res;
}

Napi::Value ToJsValue(Napi::Env env, RE::ExtraWorn& extra)
{
  auto res = Napi::Object::New(env);
  res.Set("type", Napi::String::New(env, "Worn"));
  return res;
}

Napi::Value ToJsValue(Napi::Env env, RE::ExtraWornLeft& extra)
{
  auto res = Napi::Object::New(env);
  res.Set("type", Napi::String::New(env, "WornLeft"));
  return res;
}

// THORNSWOOD (Thornswood #9080). Whose an item is: the game's stolen mark.
Napi::Value ToJsValue(Napi::Env env, RE::ExtraOwnership& extra)
{
  auto res = Napi::Object::New(env);
  res.Set("ownerId",
          Napi::Number::New(env, (extra.owner ? extra.owner->formID : 0)));
  res.Set("type", Napi::String::New(env, "Ownership"));
  return res;
}

Napi::Value ToJsValue(Napi::Env env, RE::BSExtraData* extraData)
{
  /**
   * ExtraDataList has GetByType<T> which can be used to avoid casts *
   */
  if (extraData) {
    switch (extraData->GetType()) {
      case RE::ExtraDataType::kHealth:
        return ToJsValue(env, *reinterpret_cast<RE::ExtraHealth*>(extraData));
      case RE::ExtraDataType::kCount:
        return ToJsValue(env, *reinterpret_cast<RE::ExtraCount*>(extraData));
      case RE::ExtraDataType::kEnchantment:
        return ToJsValue(env,
                         *reinterpret_cast<RE::ExtraEnchantment*>(extraData));
      case RE::ExtraDataType::kCharge:
        return ToJsValue(env, *reinterpret_cast<RE::ExtraCharge*>(extraData));
      case RE::ExtraDataType::kTextDisplayData:
        return ToJsValue(
          env, *reinterpret_cast<RE::ExtraTextDisplayData*>(extraData));
      case RE::ExtraDataType::kSoul:
        return ToJsValue(env, *reinterpret_cast<RE::ExtraSoul*>(extraData));
      case RE::ExtraDataType::kPoison:
        return ToJsValue(env, *reinterpret_cast<RE::ExtraPoison*>(extraData));
      case RE::ExtraDataType::kWorn:
        return ToJsValue(env, *reinterpret_cast<RE::ExtraWorn*>(extraData));
      case RE::ExtraDataType::kWornLeft:
        return ToJsValue(env,
                         *reinterpret_cast<RE::ExtraWornLeft*>(extraData));
      case RE::ExtraDataType::kOwnership:
        return ToJsValue(env,
                         *reinterpret_cast<RE::ExtraOwnership*>(extraData));
    }
  }
  return env.Undefined();
}

Napi::Value ToJsValue(Napi::Env env, RE::ExtraDataList* extraList)
{
  if (!extraList) {
    return env.Null();
  }

  std::vector<Napi::Value> jData;

  RE::BSReadLockGuard lock(extraList->GetLock());

  for (auto it = extraList->begin(); it != extraList->end(); ++it) {
    auto extra = ToJsValue(env, &(*it));
    if (!extra.IsUndefined()) {
      jData.push_back(extra);
    }
  }

  auto resultArray = Napi::Array::New(env, jData.size());
  for (uint32_t i = 0; i < static_cast<uint32_t>(jData.size()); i++) {
    resultArray.Set(i, jData[i]);
  }
  return resultArray;
}

Napi::Value ToJsValue(Napi::Env env,
                      RE::BSSimpleList<RE::ExtraDataList*>* extendDataList)
{
  if (!extendDataList) {
    return env.Null();
  }

  auto first = extendDataList->begin();
  auto last = extendDataList->end();

  std::vector<Napi::Value> arr;
  for (auto it = first; it != last; ++it) {
    arr.push_back(ToJsValue(env, *it));
  }

  auto resultArray = Napi::Array::New(env, arr.size());

  for (uint32_t i = 0; i < static_cast<uint32_t>(arr.size()); i++) {
    resultArray.Set(i, arr[i]);
  }

  return resultArray;
}
}

Napi::Value InventoryApi::GetExtraContainerChanges(
  const Napi::CallbackInfo& info)
{
  auto objectReferenceId =
    NapiHelper::ExtractUInt32(info[0], "objectReferenceId");

  auto refr = RE::TESForm::LookupByID<RE::TESObjectREFR>(objectReferenceId);
  if (!refr ||
      (refr->formType != RE::FormType::ActorCharacter &&
       refr->formType != RE::FormType::Reference)) {
    return info.Env().Null();
  }

  auto cntChanges = refr->extraList.GetByType<RE::ExtraContainerChanges>();

  if (!cntChanges || !cntChanges->changes || !cntChanges->changes->entryList) {
    return info.Env().Null();
  }

  auto first = cntChanges->changes->entryList->begin();
  auto last = cntChanges->changes->entryList->end();

  std::vector<Napi::Value> res;

  for (auto it = first; it != last; ++it) {
    const auto baseID = (*it)->object ? (*it)->object->formID : 0;

    auto jEntry = Napi::Object::New(info.Env());
    jEntry.Set("countDelta", (*it)->countDelta);
    jEntry.Set("baseId", Napi::Number::New(info.Env(), baseID));
    jEntry.Set("extendDataList", ToJsValue(info.Env(), (*it)->extraLists));

    res.push_back(jEntry);
  }

  auto resultArray = Napi::Array::New(info.Env(), res.size());

  for (uint32_t i = 0; i < static_cast<uint32_t>(res.size()); i++) {
    resultArray.Set(i, res[i]);
  }

  return resultArray;
}

Napi::Value InventoryApi::GetContainer(const Napi::CallbackInfo& info)
{
  auto formID = NapiHelper::ExtractUInt32(info[0], "formId");
  auto form = RE::TESForm::LookupByID<RE::TESObjectREFR>(formID);

  if (!form) {
    return Napi::Array::New(info.Env(), 0);
  }

  auto pContainer = form->As<RE::TESContainer>();

  if (!pContainer) {
    return Napi::Array::New(info.Env(), 0);
  }

  auto res = Napi::Array::New(info.Env(), pContainer->numContainerObjects);

  for (uint32_t i = 0; i < pContainer->numContainerObjects; ++i) {
    auto e = pContainer->containerObjects[i];
    auto jEntry = Napi::Object::New(info.Env());
    jEntry.Set("count", Napi::Number::New(info.Env(), e->count));
    jEntry.Set("baseId",
               Napi::Number::New(info.Env(), e->obj ? e->obj->formID : 0));
    res.Set(i, jEntry);
  }

  return res;
}

namespace {
struct BoundObject
{
  double baseId;
  int count;
  RE::BGSEquipSlot* slot;
};
enum EquipSlot
{
  BothHands = 0x13f45,
  LeftHand = 0x13f43,
  RightHand = 0x13f42
};
}

Napi::Value InventoryApi::SetInventory(const Napi::CallbackInfo& info)
{
  double formId = NapiHelper::ExtractDouble(info[0], "formId");
  Napi::Object inventory = NapiHelper::ExtractObject(info[1], "inv");

  Napi::Array entries =
    NapiHelper::ExtractArray(inventory.Get("entries"), "inv.entries");

  const int size = entries.Length();
  RE::Actor* pActor = RE::TESForm::LookupByID<RE::Actor>(formId);

  if (!pActor) {
    throw NullPointerException("pActor");
  }

  std::vector<BoundObject> objects;

  objects.reserve(size);

  for (int i = 0; i < size; ++i) {
    std::string comment = fmt::format("inv.entries[{}]", i);
    std::string comment1 = fmt::format("inv.entries[{}].baseId", i);
    std::string comment2 = fmt::format("inv.entries[{}].count", i);
    std::string comment3 = fmt::format("inv.entries[{}].worn", i);
    std::string comment4 = fmt::format("inv.entries[{}].wornLeft", i);

    Napi::Object entry =
      NapiHelper::ExtractObject(entries.Get(i), comment.data());
    double baseId =
      NapiHelper::ExtractDouble(entry.Get("baseId"), comment1.data());

    const RE::TESBoundObject* pBoundObject =
      RE::TESForm::LookupByID<RE::TESBoundObject>(baseId);

    if (!pBoundObject) {
      continue;
    }

    int count = NapiHelper::ExtractInt32(entry.Get("count"), comment2.data());

    const bool worn = (!entry.Get("worn").IsUndefined())
      ? NapiHelper::ExtractBoolean(entry.Get("worn"), comment3.data())
      : false;

    const bool wornLeft = (!entry.Get("wornLeft").IsUndefined())
      ? NapiHelper::ExtractBoolean(entry.Get("wornLeft"), comment4.data())
      : false;

    RE::BGSEquipSlot* slot = nullptr;

    if (worn || wornLeft) {
      slot = worn ? static_cast<RE::BGSEquipSlot*>(
                      RE::TESForm::LookupByID(EquipSlot::RightHand))
                  : static_cast<RE::BGSEquipSlot*>(
                      RE::TESForm::LookupByID(EquipSlot::LeftHand));
    }

    objects.push_back({ baseId, count, slot });
  }

  const auto inventoryEpoch = InventoryLoadEpoch::Capture();
  g_nativeCallRequirements.gameThrQ->AddTask([formId, objects, inventoryEpoch](Viet::Void) {
    if (!InventoryLoadEpoch::IsCurrent(inventoryEpoch)) return;
    RE::Actor* pActor = RE::TESForm::LookupByID<RE::Actor>(formId);

    if (!pActor) {
      return;
    }

    for (auto& object : objects) {
      RE::TESBoundObject* pBoundObject =
        RE::TESForm::LookupByID<RE::TESBoundObject>(object.baseId);

      if (!pBoundObject) {
        continue;
      }

      pActor->AddObjectToContainer(pBoundObject, nullptr, object.count,
                                   nullptr);
      if (object.slot) {
        RE::ActorEquipManager* manager = RE::ActorEquipManager::GetSingleton();
        bool forceEquip = pActor->GetFormID() != 0x14;
        manager->EquipObject(pActor, pBoundObject, nullptr, 1, object.slot,
                             false, forceEquip, false, false);
      }
    }
  });
  return info.Env().Undefined();
}

namespace {
// THORNSWOOD (Thornswood #1651). The extra lists of one inventory entry of
// refr, and the choice InventoryRename::Select makes out of them.
std::vector<RE::ExtraDataList*> ListsOf(RE::TESObjectREFR* refr,
                                        uint32_t baseId)
{
  std::vector<RE::ExtraDataList*> res;
  auto cntChanges =
    refr ? refr->extraList.GetByType<RE::ExtraContainerChanges>() : nullptr;
  if (!cntChanges || !cntChanges->changes || !cntChanges->changes->entryList) {
    return res;
  }
  for (auto entry : *cntChanges->changes->entryList) {
    if (!entry || !entry->object || entry->object->formID != baseId ||
        !entry->extraLists) {
      continue;
    }
    for (auto list : *entry->extraLists) {
      if (list) {
        res.push_back(list);
      }
    }
  }
  return res;
}

std::vector<RE::ExtraDataList*> ListsToRename(RE::TESObjectREFR* refr,
                                              uint32_t baseId,
                                              const std::string& from,
                                              int32_t count)
{
  auto nameOf = [](RE::ExtraDataList* list) -> std::optional<std::string> {
    auto text = list->GetByType<RE::ExtraTextDisplayData>();
    if (!text) {
      return std::string();
    }
    if (text->displayNameText || text->ownerQuest) {
      return std::nullopt;
    }
    return std::string(text->displayName.c_str());
  };
  auto countOf = [](RE::ExtraDataList* list) {
    return static_cast<int32_t>(list->GetCount());
  };
  auto isWorn = [](RE::ExtraDataList* list) {
    return list->HasType<RE::ExtraWorn>() ||
      list->HasType<RE::ExtraWornLeft>();
  };
  return InventoryRename::Select(ListsOf(refr, baseId), from, count, nameOf,
                                 countOf, isWorn);
}
}

// renameInventoryItems(refrId, baseId, from, to, count): gives `count` units
// of baseId in refr's inventory that are named `from` the name `to`, where
// they lie, so a worn piece stays worn (Thornswood #1651). Returns false, and
// changes nothing, when no set of its extra lists holds exactly those units;
// the client then applies the change by taking away and adding, as it does
// any other difference. Queued like AddItemEx, so it keeps its place among
// the inventory work of the same frame and is dropped by a load.
Napi::Value InventoryApi::RenameInventoryItems(const Napi::CallbackInfo& info)
{
  auto refrId = NapiHelper::ExtractUInt32(info[0], "refrId");
  auto baseId = NapiHelper::ExtractUInt32(info[1], "baseId");
  auto from = NapiHelper::ExtractString(info[2], "from");
  auto to = NapiHelper::ExtractString(info[3], "to");
  auto count = NapiHelper::ExtractInt32(info[4], "count");

  if (to.empty() || !g_nativeCallRequirements.gameThrQ) {
    return Napi::Boolean::New(info.Env(), false);
  }

  auto refr = RE::TESForm::LookupByID<RE::TESObjectREFR>(refrId);
  if (ListsToRename(refr, baseId, from, count).empty()) {
    return Napi::Boolean::New(info.Env(), false);
  }

  const auto inventoryEpoch = InventoryLoadEpoch::Capture();
  g_nativeCallRequirements.gameThrQ->AddTask(
    [refrId, baseId, from, to, count, inventoryEpoch](Viet::Void) {
      if (!InventoryLoadEpoch::IsCurrent(inventoryEpoch)) return;
      auto refr = RE::TESForm::LookupByID<RE::TESObjectREFR>(refrId);
      for (auto list : ListsToRename(refr, baseId, from, count)) {
        if (auto text = list->GetByType<RE::ExtraTextDisplayData>()) {
          text->SetName(to.c_str());
          continue;
        }
        auto extra = RE::malloc<RE::ExtraTextDisplayData>();
        if (extra) {
          ::new (extra) RE::ExtraTextDisplayData(to.c_str());
          list->Add(extra);
        }
      }
    });
  return Napi::Boolean::New(info.Env(), true);
}

// setWornCharge(baseId, isLeft, charge): the enchanted weapon of baseId in the
// player's right or left hand has `charge` points left, written where it lies
// (Thornswood #10528). An ExtraCharge of 0 is an empty weapon; one with no
// ExtraCharge is full. Queued like AddItemEx, so it keeps its place among the
// inventory work of the same frame and is dropped by a load.
Napi::Value InventoryApi::SetWornCharge(const Napi::CallbackInfo& info)
{
  auto baseId = NapiHelper::ExtractUInt32(info[0], "baseId");
  auto isLeft = NapiHelper::ExtractBoolean(info[1], "isLeft");
  auto charge = NapiHelper::ExtractFloat(info[2], "charge");

  if (!std::isfinite(charge) || charge < 0.f) {
    throw std::runtime_error("charge must be zero or more");
  }
  if (!g_nativeCallRequirements.gameThrQ) {
    throw NullPointerException("gameThrQ");
  }

  const auto inventoryEpoch = InventoryLoadEpoch::Capture();
  g_nativeCallRequirements.gameThrQ->AddTask(
    [baseId, isLeft, charge, inventoryEpoch](Viet::Void) {
      if (!InventoryLoadEpoch::IsCurrent(inventoryEpoch))
        return;
      for (auto list : ListsOf(RE::PlayerCharacter::GetSingleton(), baseId)) {
        if (isLeft ? !list->HasType<RE::ExtraWornLeft>()
                   : !list->HasType<RE::ExtraWorn>()) {
          continue;
        }
        if (auto extra = list->GetByType<RE::ExtraCharge>()) {
          extra->charge = charge;
          return;
        }
        auto extra = RE::malloc<RE::ExtraCharge>();
        if (extra) {
          ::new (extra) RE::ExtraCharge();
          extra->charge = charge;
          list->Add(extra);
        }
        return;
      }
    });
  return info.Env().Undefined();
}

namespace {
std::optional<std::vector<std::pair<RE::ExtraDataList*, int32_t>>>
ListsToRemove(RE::TESObjectREFR* refr, uint32_t baseId, size_t listCount,
              const std::vector<InventoryRemove::Pick>& picks)
{
  return InventoryRemove::Resolve(
    ListsOf(refr, baseId), listCount, picks, [](RE::ExtraDataList* list) {
      return static_cast<int32_t>(list->GetCount());
    });
}
}

// removeInventoryItems(refrId, baseId, listCount, indexes, counts, plain):
// takes counts[i] units of baseId away from the extra list at indexes[i] of
// refr's inventory (as getExtraContainerChanges lists them, listCount of
// them), by the game's own lists, and then `plain` units that have no list
// of their own (Thornswood #2146). Returns false, and takes nothing, when the
// game is paused (AddItemEx refuses then too) or the lists are not the ones
// the client read; InventoryRemove.h says when that is. Queued like
// AddItemEx, so it keeps its place among the inventory work of the same frame
// and is dropped by a load.
Napi::Value InventoryApi::RemoveInventoryItems(const Napi::CallbackInfo& info)
{
  auto refrId = NapiHelper::ExtractUInt32(info[0], "refrId");
  auto baseId = NapiHelper::ExtractUInt32(info[1], "baseId");
  auto listCount = NapiHelper::ExtractUInt32(info[2], "listCount");
  auto indexes = NapiHelper::ExtractArray(info[3], "indexes");
  auto counts = NapiHelper::ExtractArray(info[4], "counts");
  auto plain = NapiHelper::ExtractInt32(info[5], "plain");

  if (indexes.Length() != counts.Length()) {
    throw std::runtime_error("indexes and counts differ in length");
  }
  std::vector<InventoryRemove::Pick> picks;
  for (uint32_t i = 0; i < indexes.Length(); ++i) {
    picks.push_back({ NapiHelper::ExtractUInt32(indexes.Get(i), "indexes[i]"),
                      NapiHelper::ExtractInt32(counts.Get(i), "counts[i]") });
  }

  auto ui = RE::UI::GetSingleton();
  if (!g_nativeCallRequirements.gameThrQ || !ui || ui->GameIsPaused() ||
      plain < 0) {
    return Napi::Boolean::New(info.Env(), false);
  }

  auto refr = RE::TESForm::LookupByID<RE::TESObjectREFR>(refrId);
  auto item = RE::TESForm::LookupByID<RE::TESBoundObject>(baseId);
  if (!refr || !item || !ListsToRemove(refr, baseId, listCount, picks)) {
    return Napi::Boolean::New(info.Env(), false);
  }

  const auto inventoryEpoch = InventoryLoadEpoch::Capture();
  g_nativeCallRequirements.gameThrQ->AddTask(
    [refrId, baseId, listCount, picks, plain, inventoryEpoch](Viet::Void) {
      if (!InventoryLoadEpoch::IsCurrent(inventoryEpoch))
        return;
      auto refr = RE::TESForm::LookupByID<RE::TESObjectREFR>(refrId);
      auto item = RE::TESForm::LookupByID<RE::TESBoundObject>(baseId);
      if (!refr || !item)
        return;
      auto chosen = ListsToRemove(refr, baseId, listCount, picks);
      if (!chosen) {
        spdlog::warn("removeInventoryItems: the lists of {:x} in {:x} changed "
                     "before they were taken away; the next pass reads them "
                     "again",
                     baseId, refrId);
        return;
      }
      // Every pointer is taken before anything is removed, so a list
      // removed whole does not move the ones after it.
      for (auto& [list, units] : *chosen) {
        refr->RemoveItem(item, units, RE::ITEM_REMOVE_REASON::kRemove, list,
                         nullptr);
      }
      if (plain > 0) {
        refr->RemoveItem(item, plain, RE::ITEM_REMOVE_REASON::kRemove, nullptr,
                         nullptr);
      }
    });
  return Napi::Boolean::New(info.Env(), true);
}

// createMadePotion(formId, name, poison, effectIds, magnitudes, areas,
// durations): builds, in this session, the potion the server keeps under
// formId by its contents (Thornswood #1649), and gives it that very id, so
// the pack the server sends, and everything the client sends back about the
// bottle (drinking it, dropping it, putting it in a chest), all name the
// same id. True when a potion has that id now: built by this call, or by an
// earlier one this session (the caller keeps which contents it built under
// which id). False, building nothing, for a request that is not well formed
// (MadePotion::IsWellFormed), an effect id that is not a magic effect, or an
// id some other form already has.
//
// Built the way the game builds a brew: a new potion copied from the bottle
// the game uses for every brew (MadePotion::kPotionTemplate, or the poison
// one), with the template's effects replaced by these and its name by the
// one the game gave the brew. Synchronous, because the caller hands the new
// form to addItemEx on the next line; it runs inside the JS tick, while the
// Papyrus thread that drives it waits, the same place TESModPlatform's
// CreateNpc builds its forms.
Napi::Value InventoryApi::CreateMadePotion(const Napi::CallbackInfo& info)
{
  const auto env = info.Env();
  MadePotion::Request request;
  request.formId = NapiHelper::ExtractUInt32(info[0], "formId");
  const auto name = NapiHelper::ExtractString(info[1], "name");
  const bool poison = NapiHelper::ExtractBoolean(info[2], "poison");
  auto effectIds = NapiHelper::ExtractArray(info[3], "effectIds");
  auto magnitudes = NapiHelper::ExtractArray(info[4], "magnitudes");
  auto areas = NapiHelper::ExtractArray(info[5], "areas");
  auto durations = NapiHelper::ExtractArray(info[6], "durations");
  for (uint32_t i = 0; i < effectIds.Length(); ++i) {
    request.effectIds.push_back(
      NapiHelper::ExtractUInt32(effectIds.Get(i), "effectIds[i]"));
  }
  for (auto [array, out] :
       { std::make_pair(&magnitudes, &request.magnitudes),
         std::make_pair(&areas, &request.areas),
         std::make_pair(&durations, &request.durations) }) {
    for (uint32_t i = 0; i < array->Length(); ++i) {
      out->push_back(NapiHelper::ExtractDouble(array->Get(i), "effect value"));
    }
  }
  if (!MadePotion::IsWellFormed(request)) {
    return Napi::Boolean::New(env, false);
  }

  if (auto existing = RE::TESForm::LookupByID(request.formId)) {
    return Napi::Boolean::New(env, existing->Is(RE::FormType::AlchemyItem));
  }

  std::vector<RE::EffectSetting*> mgefs;
  for (auto id : request.effectIds) {
    auto mgef = RE::TESForm::LookupByID<RE::EffectSetting>(id);
    if (!mgef) {
      return Napi::Boolean::New(env, false);
    }
    mgefs.push_back(mgef);
  }

  auto templ = RE::TESForm::LookupByID<RE::AlchemyItem>(
    poison ? MadePotion::kPoisonTemplate : MadePotion::kPotionTemplate);
  auto factory =
    RE::IFormFactory::GetConcreteFormFactoryByType<RE::AlchemyItem>();
  if (!templ || !factory) {
    return Napi::Boolean::New(env, false);
  }
  RE::AlchemyItem* potion = factory->Create();
  if (!potion) {
    return Napi::Boolean::New(env, false);
  }

  // The game's own copy: model, icon, sounds, weight, keywords, the ENIT
  // data. Then this brew's effects in place of the template's (the copied
  // Effect objects are left alone rather than freed: a few bytes for each
  // brew built, against freeing what the copy may share).
  potion->Copy(templ);
  potion->effects.clear();
  potion->hostileCount = 0;
  for (size_t i = 0; i < mgefs.size(); ++i) {
    auto effect = new RE::Effect();
    effect->baseEffect = mgefs[i];
    effect->effectItem.magnitude = static_cast<float>(request.magnitudes[i]);
    effect->effectItem.area = static_cast<uint32_t>(request.areas[i]);
    effect->effectItem.duration = static_cast<uint32_t>(request.durations[i]);
    effect->cost =
      MadePotion::Cost(mgefs[i]->data.baseCost, effect->effectItem.magnitude,
                       effect->effectItem.duration);
    if (mgefs[i]->IsHostile()) {
      potion->hostileCount++;
    }
    potion->effects.push_back(effect);
  }
  // The first effect is the one the game named the brew after.
  potion->avEffectSetting = mgefs[0];
  potion->data.flags.reset(RE::AlchemyItem::AlchemyFlag::kCostOverride);
  if (poison) {
    potion->data.flags.reset(RE::AlchemyItem::AlchemyFlag::kMedicine);
    potion->data.flags.set(RE::AlchemyItem::AlchemyFlag::kPoison);
  } else {
    potion->data.flags.reset(RE::AlchemyItem::AlchemyFlag::kPoison);
    potion->data.flags.set(RE::AlchemyItem::AlchemyFlag::kMedicine);
  }
  if (!name.empty()) {
    potion->fullName = name.c_str();
  }
  potion->SetFormID(request.formId, false);

  return Napi::Boolean::New(
    env, RE::TESForm::LookupByID<RE::AlchemyItem>(request.formId) == potion);
}

// createMadeEnchantment(formId, weapon, effectIds, magnitudes, areas,
// durations): builds, in this session, the enchantment the server keeps
// under formId by its contents (Thornswood #4513), and gives it that very
// id, so a piece the server sends carrying it (enchantmentId) is enchanted
// with it here, and everything the client sends back about the piece names
// the same id. True when an enchantment has that id now: built by this call
// or an earlier one this session. False, building nothing, for a request
// that is not well formed (MadeEnchantment::IsWellFormed), an effect id that
// is not a magic effect, or an id some other form already has.
//
// Built the way the game builds one at an arcane enchanter: a weapon's is
// cast fire-and-forget by touch, as every weapon enchantment is, and
// armour's is a constant effect on the wearer. Synchronous, for the same
// reason createMadePotion is: the caller hands the new form to addItemEx on
// the next line.
Napi::Value InventoryApi::CreateMadeEnchantment(const Napi::CallbackInfo& info)
{
  const auto env = info.Env();
  MadePotion::Request request;
  request.formId = NapiHelper::ExtractUInt32(info[0], "formId");
  const bool weapon = NapiHelper::ExtractBoolean(info[1], "weapon");
  auto effectIds = NapiHelper::ExtractArray(info[2], "effectIds");
  auto magnitudes = NapiHelper::ExtractArray(info[3], "magnitudes");
  auto areas = NapiHelper::ExtractArray(info[4], "areas");
  auto durations = NapiHelper::ExtractArray(info[5], "durations");
  for (uint32_t i = 0; i < effectIds.Length(); ++i) {
    request.effectIds.push_back(
      NapiHelper::ExtractUInt32(effectIds.Get(i), "effectIds[i]"));
  }
  for (auto [array, out] :
       { std::make_pair(&magnitudes, &request.magnitudes),
         std::make_pair(&areas, &request.areas),
         std::make_pair(&durations, &request.durations) }) {
    for (uint32_t i = 0; i < array->Length(); ++i) {
      out->push_back(NapiHelper::ExtractDouble(array->Get(i), "effect value"));
    }
  }
  if (!MadeEnchantment::IsWellFormed(request)) {
    return Napi::Boolean::New(env, false);
  }

  if (auto existing = RE::TESForm::LookupByID(request.formId)) {
    return Napi::Boolean::New(env, existing->Is(RE::FormType::Enchantment));
  }

  std::vector<RE::EffectSetting*> mgefs;
  for (auto id : request.effectIds) {
    auto mgef = RE::TESForm::LookupByID<RE::EffectSetting>(id);
    if (!mgef) {
      return Napi::Boolean::New(env, false);
    }
    mgefs.push_back(mgef);
  }

  auto factory =
    RE::IFormFactory::GetConcreteFormFactoryByType<RE::EnchantmentItem>();
  if (!factory) {
    return Napi::Boolean::New(env, false);
  }
  RE::EnchantmentItem* enchantment = factory->Create();
  if (!enchantment) {
    return Napi::Boolean::New(env, false);
  }

  // Each effect is a new one, as createMadePotion's are.
  enchantment->effects.clear();
  enchantment->hostileCount = 0;
  for (size_t i = 0; i < mgefs.size(); ++i) {
    auto effect = new RE::Effect();
    effect->baseEffect = mgefs[i];
    effect->effectItem.magnitude = static_cast<float>(request.magnitudes[i]);
    effect->effectItem.area = static_cast<uint32_t>(request.areas[i]);
    effect->effectItem.duration = static_cast<uint32_t>(request.durations[i]);
    effect->cost =
      MadePotion::Cost(mgefs[i]->data.baseCost, effect->effectItem.magnitude,
                       effect->effectItem.duration);
    if (mgefs[i]->IsHostile()) {
      enchantment->hostileCount++;
    }
    enchantment->effects.push_back(effect);
  }
  enchantment->avEffectSetting = mgefs[0];
  enchantment->data.spellType = RE::MagicSystem::SpellType::kEnchantment;
  enchantment->data.castingType = weapon
    ? RE::MagicSystem::CastingType::kFireAndForget
    : RE::MagicSystem::CastingType::kConstantEffect;
  enchantment->data.delivery =
    weapon ? RE::MagicSystem::Delivery::kTouch : RE::MagicSystem::Delivery::kSelf;
  enchantment->data.costOverride = 0;
  enchantment->data.chargeOverride = 0;
  enchantment->data.flags.reset(
    RE::EnchantmentItem::EnchantmentFlag::kCostOverride);
  enchantment->SetFormID(request.formId, false);

  return Napi::Boolean::New(
    env,
    RE::TESForm::LookupByID<RE::EnchantmentItem>(request.formId) == enchantment);
}

// Bound gear is owned by Skyrim's active spell effect, so it is absent
// from the server's persistent pack. Return only the forms of live effects.
static Napi::Value GetActiveBoundItems(const Napi::CallbackInfo& info)
{
  const auto actorId = NapiHelper::ExtractUInt32(info[0], "actorId");
  const auto env = info.Env();
  auto ids = Napi::Array::New(env);
  auto* actor = RE::TESForm::LookupByID<RE::Actor>(actorId);
  auto* target = actor ? actor->AsMagicTarget() : nullptr;
  auto* effects = target ? target->GetActiveEffectList() : nullptr;
  if (!effects) {
    return ids;
  }

  uint32_t i = 0;
  for (auto* active : *effects) {
    if (!active || active->flags.any(RE::ActiveEffect::Flag::kInactive,
                                     RE::ActiveEffect::Flag::kDispelled)) {
      continue;
    }
    const auto* effect = active->GetBaseObject();
    if (!effect ||
        effect->GetArchetype() != RE::EffectSetting::Archetype::kBoundWeapon ||
        !effect->data.associatedForm ||
        effect->data.associatedForm->GetFormType() != RE::FormType::Weapon) {
      continue;
    }
    ids.Set(i++, Napi::Number::New(env, effect->data.associatedForm->GetFormID()));
    const auto* weapon = effect->data.associatedForm->As<RE::TESObjectWEAP>();
    if (weapon && weapon->IsBow()) {
      // Bound arrows have this keyword in Skyrim.esm. The MGEF projectile
      // points at the shot projectile (PROJ), not the inventory item (AMMO).
      constexpr uint32_t kBoundArrowKeyword = 0x10d501;
      auto* keyword = RE::TESForm::LookupByID<RE::BGSKeyword>(kBoundArrowKeyword);
      const auto* ammo = actor->GetCurrentAmmo();
      if (ammo && keyword && ammo->AsKeywordForm()->HasKeyword(keyword)) {
        ids.Set(i++, Napi::Number::New(env, ammo->GetFormID()));
      }
    }
  }
  return ids;
}

/*
  THORNSWOOD (Thornswood #9059). Favourites kept across logins.

  The game keeps which items and spells are favourites on the save: an
  item's on its inventory entry (an ExtraHotkey on one of its extra lists),
  a spell's or shout's in MagicFavorites. Every spawn here starts from a
  throwaway save, so the Favorites menu was empty at every login. The
  server keeps them per character now, and these two give a plugin what it
  needs for that:

    getFavorites()                  the form ids the player holds as
                                    favourites now: every inventory entry
                                    the game marks favourite, then every
                                    spell and shout in MagicFavorites.
    setFavorited(formId, favorited) marks the item or the spell or shout a
                                    favourite, or takes the mark off, the
                                    way the inventory and magic menus do.
                                    False, and nothing done, when the player
                                    holds no such item and knows no such
                                    spell or shout. Queued like AddItemEx, so
                                    it runs after the inventory work of the
                                    same frame and is dropped by a load.
*/
namespace {
RE::InventoryChanges* PlayerChanges()
{
  auto player = RE::PlayerCharacter::GetSingleton();
  auto cntChanges = player
    ? player->extraList.GetByType<RE::ExtraContainerChanges>()
    : nullptr;
  return cntChanges ? cntChanges->changes : nullptr;
}

RE::InventoryEntryData* PlayerEntry(uint32_t baseId)
{
  auto changes = PlayerChanges();
  if (!changes || !changes->entryList) {
    return nullptr;
  }
  for (auto entry : *changes->entryList) {
    if (entry && entry->object && entry->object->formID == baseId) {
      return entry;
    }
  }
  return nullptr;
}

bool IsMagic(RE::TESForm* form)
{
  return form &&
    (form->Is(RE::FormType::Spell) || form->Is(RE::FormType::Shout));
}

// Whether the player knows this spell or shout, so a favourite never puts
// one in the menu that the player could not cast.
bool PlayerKnows(RE::TESForm* form)
{
  auto player = RE::PlayerCharacter::GetSingleton();
  if (!player || !form) {
    return false;
  }
  if (auto spell = form->As<RE::SpellItem>()) {
    return player->HasSpell(spell);
  }
  auto shout = form->As<RE::TESShout>();
  auto base = player->GetActorBase();
  auto data = base ? base->actorEffects : nullptr;
  if (!shout || !data || !data->shouts) {
    return false;
  }
  for (uint32_t i = 0; i < data->numShouts; ++i) {
    if (data->shouts[i] == shout) {
      return true;
    }
  }
  return false;
}

// The extra list of an entry that carries its favourite mark, else its
// first, else none: what the inventory menu hands the game.
RE::ExtraDataList* FavoriteList(RE::InventoryEntryData* entry)
{
  if (!entry->extraLists || entry->extraLists->empty()) {
    return nullptr;
  }
  for (auto list : *entry->extraLists) {
    if (list && list->HasType<RE::ExtraHotkey>()) {
      return list;
    }
  }
  return entry->extraLists->front();
}
}

Napi::Value InventoryApi::GetFavorites(const Napi::CallbackInfo& info)
{
  std::vector<uint32_t> ids;
  auto changes = PlayerChanges();
  if (changes && changes->entryList) {
    for (auto entry : *changes->entryList) {
      if (entry && entry->object && entry->IsFavorited()) {
        ids.push_back(entry->object->formID);
      }
    }
  }
  if (auto magic = RE::MagicFavorites::GetSingleton()) {
    for (auto form : magic->spells) {
      if (form) {
        ids.push_back(form->formID);
      }
    }
  }
  auto res = Napi::Array::New(info.Env(), ids.size());
  for (uint32_t i = 0; i < static_cast<uint32_t>(ids.size()); ++i) {
    res.Set(i, Napi::Number::New(info.Env(), ids[i]));
  }
  return res;
}

Napi::Value InventoryApi::SetFavorited(const Napi::CallbackInfo& info)
{
  auto formId = NapiHelper::ExtractUInt32(info[0], "formId");
  bool favorited = NapiHelper::ExtractBoolean(info[1], "favorited");

  if (!g_nativeCallRequirements.gameThrQ) {
    return Napi::Boolean::New(info.Env(), false);
  }
  auto form = RE::TESForm::LookupByID(formId);
  const bool magic = IsMagic(form);
  if (!form || (magic ? !PlayerKnows(form) : !PlayerEntry(formId))) {
    return Napi::Boolean::New(info.Env(), false);
  }

  const auto inventoryEpoch = InventoryLoadEpoch::Capture();
  g_nativeCallRequirements.gameThrQ->AddTask([formId, favorited, magic,
                                              inventoryEpoch](Viet::Void) {
    if (!InventoryLoadEpoch::IsCurrent(inventoryEpoch))
      return;
    auto form = RE::TESForm::LookupByID(formId);
    if (magic) {
      auto favorites = RE::MagicFavorites::GetSingleton();
      if (!favorites || !PlayerKnows(form))
        return;
      const bool has =
        std::find(favorites->spells.begin(), favorites->spells.end(), form) !=
        favorites->spells.end();
      if (favorited && !has) {
        favorites->SetFavorite(form);
      } else if (!favorited && has) {
        favorites->RemoveFavorite(form);
      }
      return;
    }
    auto changes = PlayerChanges();
    auto entry = PlayerEntry(formId);
    if (!changes || !entry || entry->IsFavorited() == favorited)
      return;
    if (favorited) {
      changes->SetFavorite(entry, FavoriteList(entry));
    } else {
      changes->RemoveFavorite(entry, FavoriteList(entry));
    }
  });
  return Napi::Boolean::New(info.Env(), true);
}

void InventoryApi::Register(Napi::Env env, Napi::Object& exports)
{
  exports.Set(
    "getFavorites",
    Napi::Function::New(env, NapiHelper::WrapCppExceptions(GetFavorites)));
  exports.Set(
    "setFavorited",
    Napi::Function::New(env, NapiHelper::WrapCppExceptions(SetFavorited)));
  exports.Set("createMadePotion",
              Napi::Function::New(
                env, NapiHelper::WrapCppExceptions(CreateMadePotion)));
  exports.Set("createMadeEnchantment",
              Napi::Function::New(
                env, NapiHelper::WrapCppExceptions(CreateMadeEnchantment)));
  exports.Set("renameInventoryItems",
              Napi::Function::New(
                env, NapiHelper::WrapCppExceptions(RenameInventoryItems)));
  exports.Set("removeInventoryItems",
              Napi::Function::New(
                env, NapiHelper::WrapCppExceptions(RemoveInventoryItems)));
  exports.Set(
    "setWornCharge",
    Napi::Function::New(env, NapiHelper::WrapCppExceptions(SetWornCharge)));
  // Call after synchronous inventory native dispatch. Completion means its
  // queued work has run; callers must still compare actual inventory to the
  // authoritative snapshot, since a paused AddItemEx can reject the call.
  exports.Set("getInventoryQueueFence", Napi::Function::New(
    env, NapiHelper::WrapCppExceptions([](const Napi::CallbackInfo& info) -> Napi::Value {
      if (!g_nativeCallRequirements.gameThrQ) { throw NullPointerException("gameThrQ"); }
      auto complete = CreateInventoryQueueFence(*g_nativeCallRequirements.gameThrQ);
      return Napi::Function::New(info.Env(), [complete](const Napi::CallbackInfo& poll) {
        return Napi::Boolean::New(poll.Env(), complete());
      });
    })));
  exports.Set("getActiveBoundItems",
              Napi::Function::New(
                env, NapiHelper::WrapCppExceptions(GetActiveBoundItems)));
  exports.Set("getExtraContainerChanges",
              Napi::Function::New(
                env, NapiHelper::WrapCppExceptions(GetExtraContainerChanges)));
  exports.Set(
    "getContainer",
    Napi::Function::New(env, NapiHelper::WrapCppExceptions(GetContainer)));
  exports.Set(
    "setInventory",
    Napi::Function::New(env, NapiHelper::WrapCppExceptions(SetInventory)));
  // THORNSWOOD: the Server Mechanics package's equipment panel. An arrow's
  // or bolt's base damage, as the server's equipment overrides say, so what
  // the game shows is what the server deals. Plugin records are untouched.
  exports.Set(
    "setAmmoBaseDamage",
    Napi::Function::New(
      env, NapiHelper::WrapCppExceptions([](const Napi::CallbackInfo& info) {
        const auto id = NapiHelper::ExtractUInt32(info[0], "ammoId");
        auto* ammo = RE::TESForm::LookupByID<RE::TESAmmo>(id);
        const auto damage = NapiHelper::ExtractFloat(info[1], "damage");
        if (!ammo || !std::isfinite(damage) || damage < 0.f) {
          throw std::runtime_error("Invalid ammo damage");
        }
        ammo->GetRuntimeData().data.damage = damage;
        return info.Env().Undefined();
      })));
}
