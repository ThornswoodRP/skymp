#pragma once
#include "MessageBase.h"
#include "MsgType.h"
#include <type_traits>

// THORNSWOOD (Thornswood #9463). Sent by a person's game when a lockpick
// broke in Skyrim's lockpicking game. refrId is the reference whose lock
// they were working and count the picks that broke. The server takes the
// picks out of its own copy of the pack if they are at that reference
// (MpObjectReference::BreakLockpicks).
struct BreakLockpickMessage : public MessageBase<BreakLockpickMessage>
{
  static constexpr auto kMsgType =
    std::integral_constant<char, static_cast<char>(MsgType::BreakLockpick)>{};

  template <class Archive>
  void Serialize(Archive& archive)
  {
    archive.Serialize("t", kMsgType)
      .Serialize("refrId", refrId)
      .Serialize("count", count);
  }

  uint32_t refrId = 0;
  uint32_t count = 0;
};
