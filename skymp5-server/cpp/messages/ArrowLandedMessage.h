#pragma once
#include "MessageBase.h"
#include "MsgType.h"
#include <array>
#include <type_traits>

// THORNSWOOD (Thornswood #8993). Sent by the game whose person shot the
// arrow when that arrow comes to rest in the world: where it lies and how it
// is turned, in degrees, in the shooter's cell or world. The server puts the
// arrow there for everybody (ActionListener::OnArrowLanded). An arrow that
// stuck in a body is not sent.
struct ArrowLandedMessage : public MessageBase<ArrowLandedMessage>
{
  static constexpr auto kMsgType =
    std::integral_constant<char, static_cast<char>(MsgType::ArrowLanded)>{};

  template <class Archive>
  void Serialize(Archive& archive)
  {
    archive.Serialize("t", kMsgType)
      .Serialize("ammoId", ammoId)
      .Serialize("pos", pos)
      .Serialize("rot", rot);
  }

  uint32_t ammoId = 0;
  std::array<float, 3> pos = { 0.f, 0.f, 0.f };
  std::array<float, 3> rot = { 0.f, 0.f, 0.f };
};
