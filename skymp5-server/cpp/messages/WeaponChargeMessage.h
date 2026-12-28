#pragma once
#include "MessageBase.h"
#include "MsgType.h"
#include <type_traits>

// THORNSWOOD (Thornswood #10528). What the enchanted weapon in a person's hand
// has left, in points. Sent to them alone, after a blow, a refill, or an equip
// their game reported another charge for (WeaponCharge::Tell).
struct WeaponChargeMessage : public MessageBase<WeaponChargeMessage>
{
  static constexpr auto kMsgType =
    std::integral_constant<char, static_cast<char>(MsgType::WeaponCharge)>{};

  template <class Archive>
  void Serialize(Archive& archive)
  {
    archive.Serialize("t", kMsgType)
      .Serialize("weaponId", weaponId)
      .Serialize("isLeft", isLeft)
      .Serialize("charge", charge);
  }

  uint32_t weaponId = 0;
  bool isLeft = false;
  float charge = 0.f;
};
