#include "WeaponCharge.h"

#include "ActorCombatValues.h"
#include "MpActor.h"
#include "WeaponChargeMessage.h"
#include "WorldState.h"
#include "libespm/espm.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <spdlog/spdlog.h>

namespace WeaponCharge {
namespace {
// ENIT's flag for an enchantment whose cost somebody typed in. Any other's is
// worked out from its effects, and the number stored beside it is stale (Shock
// 06 stores 5 for the 47 the game takes).
constexpr uint32_t kCostTypedIn = 1;

// The effect's base cost as an enchantment of that plugin takes it. The game
// works the cost out as it loads the enchantment, when no later plugin has
// changed the effect yet: Dragonborn makes Flames dearer (1.5 to 2.5 for each
// point), and Skyrim's own Staff of Flames costs 14 a second all the same.
float BaseCostFor(WorldState& world, uint32_t effectId, uint16_t fileIdx)
{
  float cost = 0.f;
  for (const auto& version :
       world.GetEspm().GetBrowser().LookupByIdAll(effectId)) {
    const auto* effect = espm::Convert<espm::MGEF>(version.rec);
    if (effect && version.fileIdx <= fileIdx) {
      cost = effect->GetData(world.GetEspmCache()).data.baseCost;
    }
  }
  return cost;
}

float EffectCost(float base, float magnitude, uint32_t duration)
{
  const float size = std::max(magnitude, 1.f) *
    static_cast<float>(duration ? duration : 10) / 10.f;
  return base * std::pow(size, 1.1f);
}

struct Enchantment
{
  float most = 0.f;
  float cost = 0.f;
  bool isStaff = false;
  bool isHeld = false;
};

// The wielder's share of what an effect costs.
float ShareOf(WorldState& world, const MpActor* wielder, uint32_t effectId)
{
  return wielder
    ? ActorCombatValues::CastCostMult(
        *wielder, espm::GetData<espm::MGEF>(effectId, &world).data.magicSkill)
    : 1.f;
}

std::optional<Enchantment> Read(WorldState& world,
                                const Inventory::Entry& weapon,
                                const MpActor* wielder)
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
      res.cost +=
        EffectCost(espm::GetData<espm::MGEF>(e.effectId, &world).data.baseCost,
                   e.magnitude, e.duration) *
        ShareOf(world, wielder, e.effectId);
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
  res.isStaff =
    data.weapDNAM && data.weapDNAM->animType == espm::WEAP::AnimType::Staff;
  if (!ench.enchantmentItem ||
      (!res.isStaff &&
       ench.enchantmentItem->delivery != espm::SPEL::Delivery::Contact)) {
    return std::nullopt;
  }
  res.isHeld = res.isStaff &&
    ench.enchantmentItem->castType == espm::SPEL::CastType::Concentration;
  if (ench.enchantmentItem->flags & kCostTypedIn) {
    // Its first effect's school stands for the whole.
    res.cost = static_cast<float>(ench.enchantmentItem->cost) *
      (ench.effects.empty()
         ? 1.f
         : ShareOf(world, wielder,
                   found.ToGlobalId(ench.effects.front().effectId)));
    return res;
  }
  for (const auto& e : ench.effects) {
    // What is held costs the same each second, however long its effects last.
    const auto effectId = found.ToGlobalId(e.effectId);
    res.cost +=
      EffectCost(BaseCostFor(world, effectId, found.fileIdx), e.magnitude,
                 res.isHeld ? 0 : e.duration) *
      ShareOf(world, wielder, effectId);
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

// Whether the staff that hand streams from is still in it.
bool HoldsStreamsStaff(const MpActor& caster, size_t hand)
{
  const auto held = Held(caster, hand);
  return held && held->baseId == caster.GetSpellStreamStaff(hand);
}

// The staff in that hand, None when it never runs out in theirs.
std::optional<Charge> OfStaff(const MpActor& caster, size_t hand)
{
  const auto held = Held(caster, hand);
  if (!held || caster.GetUserId() == Networking::InvalidUserId) {
    return std::nullopt;
  }
  const auto charge = Of(*caster.GetParent(), *held, &caster);
  return charge && charge->isStaff ? charge : std::nullopt;
}

bool Take(MpActor& person, size_t hand, const Charge& charge, float points)
{
  if (person.EditHeldWeapon(hand, [&](Inventory::Entry& e) {
        SetLeft(e, charge, charge.left - points);
      })) {
    return true;
  }
  spdlog::error("WeaponCharge {:x} - the pack has no weapon like the one in "
                "hand {}",
                person.GetFormId(), hand);
  return false;
}

// The stream is asked for its cost every second, and at the moment the staff
// runs dry when that comes first.
void QueueStreamCost(WorldState& world, uint32_t casterId, size_t hand,
                     uint64_t streamId, const Charge& charge)
{
  const float seconds = std::min(1.f, charge.left / charge.cost);
  const std::chrono::milliseconds wait(
    static_cast<int64_t>(std::ceil(seconds * 1000.f)));
  world.SetEffectTimer(wait).Then(
    [&world, casterId, hand, streamId](Viet::Void) {
      const auto form = world.LookupFormByIdNoLoad(casterId);
      const auto caster = form ? form->AsActor() : nullptr;
      if (!caster || !caster->IsSpellStreaming(hand, streamId)) {
        return;
      }
      SpendOnStream(*caster, hand, world.GetTimerNow());
      EndStreamOfStaffPutAway(*caster, hand, world.GetTimerNow());
      if (!caster->IsSpellStreaming(hand, streamId)) {
        return;
      }
      Tell(*caster, hand);
      const auto charge = OfStaff(*caster, hand);
      if (caster->IsDead() || !charge || !charge->isHeld ||
          charge->left <= 0.f) {
        caster->EndSpellStream(hand, world.GetTimerNow());
        return;
      }
      QueueStreamCost(world, casterId, hand, streamId, *charge);
    });
}
}

std::optional<Charge> Of(WorldState& worldState,
                         const Inventory::Entry& weapon,
                         const MpActor* wielder)
{
  const auto read = Read(worldState, weapon, wielder);
  if (!read || !std::isfinite(read->most) || !std::isfinite(read->cost) ||
      read->most <= 0.f || read->cost <= 0.f) {
    return std::nullopt;
  }
  Charge res;
  res.most = read->most;
  res.cost = read->cost;
  res.isStaff = read->isStaff;
  res.isHeld = read->isHeld;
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
  const auto charge = Of(*striker.GetParent(), *held, &striker);
  if (!charge || charge->isStaff) {
    return true;
  }
  return charge->EnoughForOne() && Take(striker, hand, *charge, charge->cost);
}

bool SpendOnCast(MpActor& caster, size_t hand)
{
  const auto charge = OfStaff(caster, hand);
  if (!charge) {
    return true;
  }
  if (charge->isHeld) {
    return charge->left > 0.f;
  }
  return charge->EnoughForOne() && Take(caster, hand, *charge, charge->cost);
}

void CountStream(MpActor& caster, size_t hand, uint64_t streamId)
{
  const auto charge = OfStaff(caster, hand);
  if (!charge || !charge->isHeld) {
    return;
  }
  auto& world = *caster.GetParent();
  caster.CountSpellStream(hand, Held(caster, hand)->baseId,
                          world.GetTimerNow());
  QueueStreamCost(world, caster.GetFormId(), hand, streamId, *charge);
}

void SpendOnStream(MpActor& caster, size_t hand,
                   std::chrono::system_clock::time_point now)
{
  const float seconds = caster.TakeSpellStreamSeconds(hand, now);
  if (seconds <= 0.f || !HoldsStreamsStaff(caster, hand)) {
    return;
  }
  if (const auto charge = OfStaff(caster, hand)) {
    Take(caster, hand, *charge, charge->cost * seconds);
  }
}

void EndStreamOfStaffPutAway(MpActor& caster, size_t hand,
                             std::chrono::system_clock::time_point now)
{
  if (caster.GetSpellStreamStaff(hand) && !HoldsStreamsStaff(caster, hand)) {
    caster.EndSpellStream(hand, now);
  }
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
