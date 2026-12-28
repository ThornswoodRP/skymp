#pragma once
#include "MessageBase.h"
#include "MsgType.h"
#include <optional>
#include <type_traits>

// THORNSWOOD (Thornswood #10528). Sent by a person's game when they used a
// filled soul gem on an enchanted weapon in their inventory. The server spends
// the gem and fills the weapon (WeaponCharge::Refill), or gives their game its
// pack back.
struct RefillWeaponMessage : public MessageBase<RefillWeaponMessage>
{
  static constexpr auto kMsgType =
    std::integral_constant<char, static_cast<char>(MsgType::RefillWeapon)>{};

  template <class Archive>
  void Serialize(Archive& archive)
  {
    archive.Serialize("t", kMsgType)
      .Serialize("gemId", gemId)
      .Serialize("soul", soul)
      .Serialize("weaponId", weaponId)
      .Serialize("enchantmentId", enchantmentId)
      .Serialize("isWorn", isWorn)
      .Serialize("isLeft", isLeft)
      .Serialize("chargeBefore", chargeBefore);
  }

  uint32_t gemId = 0;
  uint8_t soul = 0;
  uint32_t weaponId = 0;
  // The enchantment somebody put on it, 0 for the record's own.
  uint32_t enchantmentId = 0;
  bool isWorn = false;
  bool isLeft = false;
  // What their game had left on it, none for full.
  std::optional<float> chargeBefore;
};
