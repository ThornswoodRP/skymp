#pragma once
#include "MessageBase.h"
#include "MsgType.h"
#include <optional>
#include <type_traits>

struct ActivateMessage : public MessageBase<ActivateMessage>
{
  static constexpr auto kMsgType =
    std::integral_constant<char, static_cast<char>(MsgType::Activate)>{};

  struct Data
  {
    template <class Archive>
    void Serialize(Archive& archive)
    {
      archive.Serialize("t", kMsgType)
        .Serialize("caster", caster)
        .Serialize("target", target)
        .Serialize("isSecondActivation", isSecondActivation)
        .Serialize("openedLock", openedLock)
        .Serialize("robbery", robbery);
    }

    uint64_t caster = 0;
    uint64_t target = 0;
    bool isSecondActivation = false;
    // THORNSWOOD (Thornswood #9062). True when the target's lock, shut on
    // the server, opened in the person's own game before this press (a pick
    // or their key). The server opens it first if they could have
    // (MpObjectReference::OpenLock), in the same message as the press, so
    // the two never arrive in the wrong order.
    std::optional<bool> openedLock;
    // Present in the newer adventure-key UI; absent from older clients.
    std::optional<bool> robbery;
  };

  template <class Archive>
  void Serialize(Archive& archive)
  {
    archive.Serialize("t", kMsgType).Serialize("data", data);
  }

  Data data;
};
