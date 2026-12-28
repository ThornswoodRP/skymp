#include "WeaponCharge.h"

#include "MpActor.h"
#include "WeaponChargeMessage.h"
#include "WorldState.h"
#include "libespm/espm.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <spdlog/spdlog.h>

namespace WeaponCharge {
namespace {
// ENIT's flag for an enchantment whose cost somebody typed in. Any other's is
// worked out from its effects, and the number stored beside it is stale (Shock
// 06 stores 5 for the 47 the game takes).
constexpr uint32_t kCostTypedIn = 1;

float EffectCost(WorldState& world, uint32_t effectId, float magnitude,
                 uint32_t duration)
{
  const float base = espm::GetData<espm::MGEF>(effectId, &world).data.baseCost;
  const float size = std::max(magnitude, 1.f) *
    static_cast<float>(duration ? duration : 10) / 10.f;
  return base * std::pow(size, 1.1f);
}

struct Enchantment
{
  float most = 0.f;
  float cost = 0.f;
};

std::optional<Enchantment> Read(WorldState& world,
                                const Inventory::Entry& weapon)
{
  if (!world.HasEspm()) {
    return std::nullopt;
  }
  const auto& browser = world.GetEspm().GetBrowser();
  const auto record = browser.LookupById(weapon.baseId);
  const auto* base = espm::Convert<espm::WEAP>(record.rec);
  if (!base) {
    return std::nullopt;
  }
  const auto data = base->GetData(world.GetEspmCache());
  Enchantment res;
  if (weapon.madeEnchantment) {
    if (!weapon.madeEnchantment->weapon) {
      return std::nullopt;
    }
    res.most = weapon.maxCharge.value_or(0.f);
    for (const auto& e : weapon.madeEnchantment->effects) {
      res.cost += EffectCost(world, e.effectId, e.magnitude, e.duration);
    }
    return res;
  }
  uint32_t enchantmentId = weapon.enchantmentId.value_or(0);
  if (enchantmentId) {
    res.most = weapon.maxCharge.value_or(0.f);
  } else if (data.enchantmentFormId) {
    enchantmentId = record.ToGlobalId(data.enchantmentFormId);
    res.most = data.enchantmentCharge;
  }
  const auto found = browser.LookupById(enchantmentId);
  const auto* enchantment = espm::Convert<espm::ENCH>(found.rec);
  if (!enchantment) {
    return std::nullopt;
  }
  const auto ench = enchantment->GetData(world.GetEspmCache());
  if (!ench.enchantmentItem ||
      ench.enchantmentItem->delivery != espm::SPEL::Delivery::Contact) {
    return std::nullopt;
  }
  if (ench.enchantmentItem->flags & kCostTypedIn) {
    res.cost = static_cast<float>(ench.enchantmentItem->cost);
    return res;
  }
  for (const auto& e : ench.effects) {
    res.cost +=
      EffectCost(world, found.ToGlobalId(e.effectId), e.magnitude, e.duration);
  }
  return res;
}

// What a soul of this size puts back, the game's own defaults.
float SoulWorth(const WorldState& world, uint8_t soul)
{
  static constexpr std::array<std::pair<const char*, float>, 5> kWorth{ {
    { "iSoulLevelValuePetty", 250.f },
    { "iSoulLevelValueLesser", 500.f },
    { "iSoulLevelValueCommon", 1000.f },
    { "iSoulLevelValueGreater", 2000.f },
    { "iSoulLevelValueGrand", 3000.f },
  } };
  if (soul < 1 || soul > kWorth.size()) {
    return 0.f;
  }
  const auto& [name, worth] = kWorth[soul - 1];
  return world.GetGameSetting(name, worth);
}

void SetLeft(Inventory::Entry& weapon, const Charge& charge, float left)
{
  if (left >= charge.most) {
    weapon.chargePercent.reset();
  } else {
    weapon.chargePercent = std::max(left, 0.f);
  }
}

std::optional<Inventory::Entry> Held(const MpActor& person, size_t hand)
{
  return hand < 2 ? person.GetEquippedWeapon()[hand] : std::nullopt;
}
}

std::optional<Charge> Of(WorldState& worldState,
                         const Inventory::Entry& weapon)
{
  const auto read = Read(worldState, weapon);
  if (!read || !std::isfinite(read->most) || !std::isfinite(read->cost) ||
      read->most <= 0.f || read->cost <= 0.f) {
    return std::nullopt;
  }
  Charge res;
  res.most = read->most;
  res.cost = read->cost;
  res.left =
    std::clamp(weapon.chargePercent.value_or(res.most), 0.f, res.most);
  return res;
}

bool SpendOnBlow(MpActor& striker, size_t hand)
{
  const auto held = Held(striker, hand);
  if (!held || striker.GetUserId() == Networking::InvalidUserId) {
    return true;
  }
  const auto charge = Of(*striker.GetParent(), *held);
  if (!charge) {
    return true;
  }
  if (!charge->EnoughForABlow()) {
    return false;
  }
  if (!striker.EditHeldWeapon(hand, [&](Inventory::Entry& e) {
        SetLeft(e, *charge, charge->left - charge->cost);
      })) {
    spdlog::error("WeaponCharge::SpendOnBlow {:x} - the pack has no {:x} like "
                  "the one in hand",
                  striker.GetFormId(), held->baseId);
    return false;
  }
  return true;
}

void Tell(MpActor& person, size_t hand)
{
  const auto held = Held(person, hand);
  if (!held || person.GetUserId() == Networking::InvalidUserId) {
    return;
  }
  const auto charge = Of(*person.GetParent(), *held);
  if (!charge) {
    return;
  }
  WeaponChargeMessage message;
  message.weaponId = held->baseId;
  message.isLeft = hand == 0;
  message.charge = charge->left;
  person.SendToUser(message, true);
}

bool Refill(MpActor& person, uint32_t gemId, uint8_t soul, uint32_t weaponId,
            uint32_t enchantmentId, std::optional<size_t> hand,
            std::optional<float> chargeBefore)
{
  auto& world = *person.GetParent();
  const auto lookup = world.GetEspm().GetBrowser().LookupById(gemId);
  const auto* record = espm::Convert<espm::SLGM>(lookup.rec);
  if (!record) {
    return false;
  }
  const auto gemData = record->GetData(world.GetEspmCache());
  Inventory pack = person.GetInventory();
  const auto gem = std::find_if(pack.entries.begin(), pack.entries.end(),
                                [&](const Inventory::Entry& e) {
                                  return e.count > 0 && e.baseId == gemId &&
                                    e.soul.value_or(gemData.soul) == soul;
                                });
  const float worth = SoulWorth(world, soul);
  if (gem == pack.entries.end() || worth <= 0.f) {
    return false;
  }

  std::optional<Inventory::Entry> weapon;
  if (hand) {
    weapon = Held(person, *hand);
    if (weapon &&
        (weapon->baseId != weaponId ||
         weapon->enchantmentId.value_or(0) != enchantmentId)) {
      weapon.reset();
    }
  } else {
    Inventory::Entry asked(weaponId, 1);
    asked.chargePercent = chargeBefore;
    for (const auto& e : pack.entries) {
      const auto charge = e.count > 0 && e.baseId == weaponId &&
          e.enchantmentId.value_or(0) == enchantmentId
        ? Of(world, e)
        : std::nullopt;
      if (charge && charge->left < charge->most &&
          (!weapon || e.ChargeApart(asked) < weapon->ChargeApart(asked))) {
        weapon = e;
      }
    }
  }
  const auto charge = weapon ? Of(world, *weapon) : std::nullopt;
  if (!charge || charge->left >= charge->most) {
    return false;
  }

  Inventory::Entry spent = *gem;
  spent.count = 1;
  const auto refill = [&](Inventory::Entry& e) {
    SetLeft(e, *charge, charge->left + worth);
  };
  if (hand) {
    if (!person.EditHeldWeapon(*hand, refill)) {
      return false;
    }
    pack = person.GetInventory();
  } else {
    Inventory::Entry one = *weapon;
    one.count = 1;
    pack.RemoveItems({ one });
    refill(one);
    pack.AddItems({ one });
  }
  pack.RemoveItems({ spent });
  // Azura's Star and the Black Star are emptied, not broken.
  if (world.HasKeyword(gemId, "ReusableSoulGem")) {
    spent.soul.reset();
    pack.AddItems({ spent });
  }
  person.SetInventory(pack);
  spdlog::info(
    "WeaponCharge {:x} - a soul of size {} in {:x} filled {:x} from "
    "{:.0f} of {:.0f}",
    person.GetFormId(), soul, gemId, weaponId, charge->left, charge->most);
  return true;
}

}
