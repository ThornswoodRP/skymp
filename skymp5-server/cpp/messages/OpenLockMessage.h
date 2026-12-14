#pragma once
#include "MessageBase.h"
#include "MsgType.h"
#include <type_traits>

// THORNSWOOD (Thornswood #9062). Sent by a person's game when a lock the
// server keeps shut opened there: Skyrim's lockpicking game was won, or the
// game opened it with the person's key. refrId is the reference the game
// names. The server opens the lock for everybody if this person could have
// opened it (MpObjectReference::OpenLock), and otherwise tells their game
// it is still locked.
struct OpenLockMessage : public MessageBase<OpenLockMessage>
{
  static constexpr auto kMsgType =
    std::integral_constant<char, static_cast<char>(MsgType::OpenLock)>{};

  template <class Archive>
  void Serialize(Archive& archive)
  {
    archive.Serialize("t", kMsgType).Serialize("refrId", refrId);
  }

  uint32_t refrId = 0;
};
