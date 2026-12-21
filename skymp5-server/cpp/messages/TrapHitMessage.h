#pragma once
#include "MessageBase.h"
#include "MsgType.h"
#include <type_traits>

// THORNSWOOD (Thornswood #8991). Sent by a person's game when a trap's moving
// part touches that person: the game's own TESTrapHitEvent, whose target is
// the person. trapId is the trap reference and kind the event's flag: 2 when
// the touch starts, 0 while it goes on, 1 when it ends. A trap hurts only
// through this: its TrapHitBase script answers OnTrapHitStart with
// ProcessTrapHit, and the event comes from the game's physics, which the
// server does not have (ActionListener::OnTrapHit).
struct TrapHitMessage : public MessageBase<TrapHitMessage>
{
  static constexpr auto kMsgType =
    std::integral_constant<char, static_cast<char>(MsgType::TrapHit)>{};

  template <class Archive>
  void Serialize(Archive& archive)
  {
    archive.Serialize("t", kMsgType)
      .Serialize("trapId", trapId)
      .Serialize("kind", kind);
  }

  uint32_t trapId = 0;
  uint32_t kind = 0;
};
