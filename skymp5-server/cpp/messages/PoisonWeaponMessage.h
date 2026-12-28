#pragma once
#include "MessageBase.h"
#include "MsgType.h"
#include <type_traits>

// THORNSWOOD (Thornswood #10529). Sent by a person's game when they put a
// poison on the weapon in their hand: the bottle, the weapon's record and
// which hand holds it. The server takes the bottle and puts the poison on the
// weapon (WeaponMagic::PutPoisonOn), or gives their game its pack back.
struct PoisonWeaponMessage : public MessageBase<PoisonWeaponMessage>
{
  static constexpr auto kMsgType =
    std::integral_constant<char, static_cast<char>(MsgType::PoisonWeapon)>{};

  template <class Archive>
  void Serialize(Archive& archive)
  {
    archive.Serialize("t", kMsgType)
      .Serialize("poisonId", poisonId)
      .Serialize("weaponId", weaponId)
      .Serialize("isLeft", isLeft);
  }

  uint32_t poisonId = 0;
  uint32_t weaponId = 0;
  bool isLeft = false;
};
