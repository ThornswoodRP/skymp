#include "CraftingEditorApi.h"
#include "SkyrimPlatform.h"
#include <nlohmann/json.hpp>
#include <RE/B/BGSConstructibleObject.h>
#include <RE/T/TESGlobal.h>
#include <cmath>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <unordered_set>

namespace {
using Json = nlohmann::json;
struct RecipeState {
  RE::BGSConstructibleObject* form = nullptr;
  RE::ContainerObject** originalItems = nullptr;
  uint32_t originalSize = 0;
  RE::TESConditionItem* originalConditions = nullptr;
  RE::TESForm* originalOutput = nullptr;
  RE::BGSKeyword* originalStation = nullptr;
  uint16_t originalCount = 0;
  std::vector<std::unique_ptr<RE::ContainerObject>> items;
  std::vector<RE::ContainerObject*> pointers;
  RE::ContainerObject** installedItems = nullptr;
  std::vector<std::unique_ptr<RE::TESConditionItem>> conditions;
  ~RecipeState() { RE::free(installedItems); }
  void Restore() {
    form->requiredItems.containerObjects = originalItems;
    form->requiredItems.numContainerObjects = originalSize;
    form->conditions.head = originalConditions; form->createdItem = originalOutput;
    form->benchKeyword = originalStation; form->data.numConstructed = originalCount;
  }
};
auto& recipes = *new std::unordered_map<uint32_t, std::unique_ptr<RecipeState>>;
uint32_t Integer(const Json& value, uint32_t min, uint32_t max) {
  if (!value.is_number()) throw std::runtime_error("Crafting number required");
  const auto n = value.get<double>();
  if (!std::isfinite(n) || n < min || n > max || std::floor(n) != n) throw std::runtime_error("Invalid crafting integer");
  return static_cast<uint32_t>(n);
}
bool IsGate(RE::TESConditionItem* item) {
  if (item->data.functionData.function != RE::FUNCTION_DATA::FunctionID::kGetGlobalValue ||
      item->data.flags.isOR || item->data.flags.global || item->data.flags.usesAliases ||
      item->data.flags.usePackData || item->data.flags.swapTarget ||
      item->data.flags.opCode != RE::CONDITION_ITEM_DATA::OpCode::kEqualTo ||
      item->data.comparisonValue.f != 1.f || item->data.object != RE::CONDITIONITEMOBJECT::kSelf) return false;
  const auto* global = static_cast<RE::TESGlobal*>(item->data.functionData.params[0]);
  return global && std::string(global->GetFormEditorID()).rfind("RecipeGV_", 0) == 0;
}
void Apply(const Json& entry) {
  const auto id = Integer(entry.at("id"), 1, UINT32_MAX);
  const auto kind = entry.at("kind").get<std::string>();
  const bool reset = entry.value("reset", false);
  if (kind == "recipe") {
    auto* form = RE::TESForm::LookupByID<RE::BGSConstructibleObject>(id);
    if (!form) throw std::runtime_error("Recipe unavailable on this client");
    auto found = recipes.find(id);
    if (reset) { if (found != recipes.end()) { found->second->Restore(); recipes.erase(found); } return; }
    const auto& value = entry.at("value");
    auto next = std::make_unique<RecipeState>(); next->form = form;
    if (found == recipes.end()) {
      next->originalItems = form->requiredItems.containerObjects; next->originalSize = form->requiredItems.numContainerObjects;
      next->originalConditions = form->conditions.head; next->originalOutput = form->createdItem;
      next->originalStation = form->benchKeyword; next->originalCount = form->data.numConstructed;
    } else {
      const auto& old = *found->second;
      next->originalItems = old.originalItems; next->originalSize = old.originalSize;
      next->originalConditions = old.originalConditions; next->originalOutput = old.originalOutput;
      next->originalStation = old.originalStation; next->originalCount = old.originalCount;
    }
    auto* output = RE::TESForm::LookupByID<RE::TESBoundObject>(Integer(value.at("output"), 1, UINT32_MAX));
    auto* station = RE::TESForm::LookupByID<RE::BGSKeyword>(Integer(value.at("station"), 1, UINT32_MAX));
    const auto count = Integer(value.at("count"), 1, 65535);
    const bool enabled = value.at("enabled").get<bool>();
    if (!output || !station || !value.at("inputs").is_array() || value.at("inputs").empty() || value.at("inputs").size() > 32)
      throw std::runtime_error("Invalid recipe forms or ingredients");
    std::unordered_set<uint32_t> seen;
    for (const auto& input : value.at("inputs")) {
      const auto inputId = Integer(input.at("id"), 1, UINT32_MAX);
      auto* item = RE::TESForm::LookupByID<RE::TESBoundObject>(inputId);
      if (!item || !seen.insert(inputId).second) throw std::runtime_error("Invalid recipe ingredient");
      next->items.emplace_back(new RE::ContainerObject(item, Integer(input.at("count"), 1, 100000)));
      next->pointers.push_back(next->items.back().get());
    }
    auto* head = next->originalConditions;
    const auto& gates = value.at("gates");
    const bool replaceNativeConditions = value.value("replaceNativeConditions", false);
    if (replaceNativeConditions && (!gates.is_array() || gates.empty()))
      throw std::runtime_error("Replacing recipe conditions requires at least one perk");
    if (!gates.is_null()) {
      if (!gates.is_array() || gates.size() > 16) throw std::runtime_error("Invalid gate count");
      if (!replaceNativeConditions) {
        for (auto* c = head; c; c = c->next) {
          if (!IsGate(c)) throw std::runtime_error("Protected client recipe conditions differ from server");
        }
      }
      head = nullptr; seen.clear();
      for (const auto& gate : gates) {
        const auto gid = Integer(gate, 1, UINT32_MAX);
        auto* global = RE::TESForm::LookupByID<RE::TESGlobal>(gid);
        if (!global || std::string(global->GetFormEditorID()).rfind("RecipeGV_", 0) != 0 || !seen.insert(gid).second)
          throw std::runtime_error("Invalid recipe global");
        auto condition = std::unique_ptr<RE::TESConditionItem>(new RE::TESConditionItem());
        condition->next = nullptr; condition->data.comparisonValue.f = 1.f;
        condition->data.functionData.function = RE::FUNCTION_DATA::FunctionID::kGetGlobalValue;
        condition->data.functionData.params[0] = global; condition->data.functionData.params[1] = nullptr;
        condition->data.object = RE::CONDITIONITEMOBJECT::kSelf;
        condition->data.flags = {}; condition->data.flags.opCode = RE::CONDITION_ITEM_DATA::OpCode::kEqualTo;
        if (!head) head = condition.get();
        if (!next->conditions.empty()) next->conditions.back()->next = condition.get();
        next->conditions.push_back(std::move(condition));
      }
    }
    next->installedItems = RE::calloc<RE::ContainerObject*>(next->pointers.size());
    if (!next->installedItems) throw std::bad_alloc();
    std::copy(next->pointers.begin(), next->pointers.end(), next->installedItems);
    // All validation/allocation finishes before replacing any live pointers.
    // Insert first as unordered_map growth may allocate; assignment below cannot fail.
    auto& stored = recipes[id];
    auto previous = std::move(stored); stored = std::move(next);
    form->requiredItems.containerObjects = stored->installedItems;
    form->requiredItems.numContainerObjects = static_cast<uint32_t>(stored->pointers.size());
    form->conditions.head = head; form->createdItem = output;
    form->benchKeyword = enabled ? station : nullptr; form->data.numConstructed = static_cast<uint16_t>(count);
  } else throw std::runtime_error("Invalid recipe kind");
}
}
void CraftingEditorApi::Register(Napi::Env env, Napi::Object& exports) {
  exports.Set("setCraftingEditorEntry", Napi::Function::New(env, NapiHelper::WrapCppExceptions([](const Napi::CallbackInfo& info) -> Napi::Value {
    const auto source = NapiHelper::ExtractString(info[0], "entry");
    if (source.size() > 65536) throw std::runtime_error("Crafting entry too large");
    const auto entry = Json::parse(source);
    auto* tasks = SKSE::GetTaskInterface();
    if (!tasks) throw std::runtime_error("Game task interface unavailable");
    auto deferred = Napi::Promise::Deferred::New(info.Env());
    tasks->AddTask([entry, deferred]() {
      std::string error;
      try {
        auto* ui = RE::UI::GetSingleton();
        if (ui && ui->IsMenuOpen(RE::CraftingMenu::MENU_NAME)) throw std::runtime_error("Close the crafting menu before applying recipe changes");
        Apply(entry);
      } catch (const std::exception& e) { error = e.what(); }
      SkyrimPlatform::GetSingleton()->AddUpdateTask([deferred, error](Napi::Env env) {
        if (static_cast<napi_env>(env) != static_cast<napi_env>(deferred.Env())) return;
        if (!error.empty()) deferred.Reject(Napi::Error::New(env, error).Value());
        else deferred.Resolve(Napi::Boolean::New(env, true));
      });
    });
    return deferred.Promise();
  })));
}
