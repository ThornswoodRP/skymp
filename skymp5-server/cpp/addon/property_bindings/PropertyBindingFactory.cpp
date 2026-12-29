#include "PropertyBindingFactory.h"

#include "ActorNeighborsBinding.h"
#include "AngleBinding.h"
#include "AppearanceBinding.h"
#include "BaseDescBinding.h"
#include "BlowDamageBinding.h"
#include "ConsoleCommandsAllowedBinding.h"
#include "CraftOutputBinding.h"
#include "CraftStockBinding.h"
#include "CraftWorkBinding.h"
#include "CustomPropertyBinding.h"
#include "DyingHealthBinding.h"
#include "EatItemScaleBinding.h"
#include "EquipmentBinding.h"
#include "GoodsShownBinding.h"
#include "HitModsBinding.h"
#include "IdxBinding.h"
#include "InventoryBinding.h"
#include "IsDeadBinding.h"
#include "IsDeletedBinding.h"
#include "IsDisabledBinding.h"
#include "IsGodModeBinding.h"
#include "IsHarvestedBinding.h"
#include "IsLockedBinding.h"
#include "IsOnlineBinding.h"
#include "IsOpenBinding.h"
#include "LastAnimEventBinding.h"
#include "LocationalDataBinding.h"
#include "LockLatchBinding.h"
#include "NeighborsBinding.h"
#include "OnlinePlayersBinding.h"
#include "OwnerBinding.h"
#include "PercentagesBinding.h"
#include "PickupNameBinding.h"
#include "PosBinding.h"
#include "ProfileIdBinding.h"
#include "RelootTimeBinding.h"
#include "RespawnPercentagesBinding.h"
#include "SpawnDelayBinding.h"
#include "SpawnPointBinding.h"
#include "SpellCastDurationMultBinding.h"
#include "SpellHoldSecondsBinding.h"
#include "TemplateChainBinding.h"
#include "TypeBinding.h"
#include "ValueAddsBinding.h"
#include "WorldOrCellDescBinding.h"

std::map<std::string, std::shared_ptr<PropertyBinding>>
PropertyBindingFactory::CreateStandardPropertyBindings()
{
  std::map<std::string, std::shared_ptr<PropertyBinding>> result;
  result["actorNeighbors"] = std::make_shared<ActorNeighborsBinding>();
  result["angle"] = std::make_shared<AngleBinding>();
  result["appearance"] = std::make_shared<AppearanceBinding>();
  result["baseDesc"] = std::make_shared<BaseDescBinding>();
  // Thornswood #10530. See BlowEvent.h.
  result["blowDamage"] = std::make_shared<BlowDamageBinding>();
  result["craftOutput"] = std::make_shared<CraftOutputBinding>();
  // Thornswood #3159. See CraftStockBinding.h.
  result["craftStock"] = std::make_shared<CraftStockBinding>();
  result["craftWork"] = std::make_shared<CraftWorkBinding>();
  result["dyingHealth"] = std::make_shared<DyingHealthBinding>();
  result["eatItemScale"] = std::make_shared<EatItemScaleBinding>();
  result["equipment"] = std::make_shared<EquipmentBinding>();
  // Thornswood #10249. See MpObjectReference::SetGoodsShownTo.
  result["goodsShown"] = std::make_shared<GoodsShownBinding>();
  result["inventory"] = std::make_shared<InventoryBinding>();
  result["isDead"] = std::make_shared<IsDeadBinding>();
  result["isGodMode"] = std::make_shared<IsGodModeBinding>();
  result["isDisabled"] = std::make_shared<IsDisabledBinding>();
  result["isDeleted"] = std::make_shared<IsDeletedBinding>();
  result["isHarvested"] = std::make_shared<IsHarvestedBinding>();
  result["isOnline"] = std::make_shared<IsOnlineBinding>();
  result["isOpen"] = std::make_shared<IsOpenBinding>();
  // Thornswood #9062. See MpObjectReference::HasLock.
  result["isLocked"] = std::make_shared<IsLockedBinding>();
  result["lockLatch"] = std::make_shared<LockLatchBinding>();
  result["locationalData"] = std::make_shared<LocationalDataBinding>();
  result["neighbors"] = std::make_shared<NeighborsBinding>();
  result["onlinePlayers"] = std::make_shared<OnlinePlayersBinding>();
  result["owner"] = std::make_shared<OwnerBinding>();
  result["percentages"] = std::make_shared<PercentagesBinding>();
  // Thornswood #9215. See PickupNameBinding.cpp.
  result["pickupName"] = std::make_shared<PickupNameBinding>();
  result["pos"] = std::make_shared<PosBinding>();
  result["profileId"] = std::make_shared<ProfileIdBinding>();
  result["spawnPoint"] = std::make_shared<SpawnPointBinding>();
  result["spellCastDurationMult"] =
    std::make_shared<SpellCastDurationMultBinding>();
  // Thornswood #10534. See SpellHoldEvent.h.
  result["spellHoldSeconds"] = std::make_shared<SpellHoldSecondsBinding>();
  result["type"] = std::make_shared<TypeBinding>();
  result["worldOrCellDesc"] = std::make_shared<WorldOrCellDescBinding>();
  result["idx"] = std::make_shared<IdxBinding>();
  result["consoleCommandsAllowed"] =
    std::make_shared<ConsoleCommandsAllowedBinding>();
  result["relootTime"] = std::make_shared<RelootTimeBinding>();
  result["spawnDelay"] = std::make_shared<SpawnDelayBinding>();
  result["templateChain"] = std::make_shared<TemplateChainBinding>();
  result["lastAnimEvent"] = std::make_shared<LastAnimEventBinding>();
  result["respawnPercentages"] = std::make_shared<RespawnPercentagesBinding>();
  result["valueAdds"] = std::make_shared<ValueAddsBinding>();
  result["hitMods"] = std::make_shared<HitModsBinding>();
  return result;
}

std::shared_ptr<PropertyBinding>
PropertyBindingFactory::CreateCustomPropertyBinding(
  const std::string& propertyName)
{
  return std::make_shared<CustomPropertyBinding>(propertyName);
}
