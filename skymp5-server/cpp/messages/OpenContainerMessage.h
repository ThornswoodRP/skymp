#pragma once
#include "MessageBase.h"
#include "MsgType.h"
#include <optional>
#include <type_traits>

struct OpenContainerMessage : public MessageBase<OpenContainerMessage>
{
  static constexpr auto kMsgType =
    std::integral_constant<char, static_cast<char>(MsgType::OpenContainer)>{};

  template <class Archive>
  void Serialize(Archive& archive)
  {
    archive.Serialize("t", kMsgType)
      .Serialize("target", target)
      .Serialize("plainPack", plainPack);
  }

  uint32_t target = 0;
  // THORNSWOOD (Thornswood #9546). Set when another person's pack opens
  // because they are down: the client opens it as a plain pack, the way a
  // companion's opens, rather than in the steal window.
  std::optional<bool> plainPack;
};
