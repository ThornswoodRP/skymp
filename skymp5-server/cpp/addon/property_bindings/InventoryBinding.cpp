#include "InventoryBinding.h"
#include "NapiHelper.h"

Napi::Value InventoryBinding::Get(Napi::Env env, ScampServer& scampServer,
                                  uint32_t formId)
{
  auto& partOne = scampServer.GetPartOne();

  auto& refr = partOne->worldState.GetFormAt<MpObjectReference>(formId);
  // Thornswood #8404: an item's reference is the server's own.
  return NapiHelper::ParseJson(env,
                               refr.GetInventory().WithoutReferences().ToJson());
}

void InventoryBinding::Set(Napi::Env env, ScampServer& scampServer,
                           uint32_t formId, Napi::Value newValue)
{
  auto& partOne = scampServer.GetPartOne();

  auto& refr = partOne->worldState.GetFormAt<MpObjectReference>(formId);
  if (newValue.IsObject()) {
    auto inventoryDump = NapiHelper::Stringify(env, newValue);
    nlohmann::json j = nlohmann::json::parse(inventoryDump);
    // Read whole before the pack is touched: a count the pack cannot hold
    // throws here, and the pack is left as it was (Thornswood #5819).
    auto inventory = Inventory::FromGamemodeJson(j);
    // Thornswood #8404: the pack keeps its items' references while it still
    // holds those items.
    refr.SetInventory(
      Inventory::KeepReferences(refr.GetInventory(), inventory));
  } else {
    refr.SetInventory(Inventory());
  }
}
