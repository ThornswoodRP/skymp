#pragma once
#include "MessageBase.h"
#include "MsgType.h"
#include <optional>
#include <string>
#include <type_traits>

// Thornswood #4566. An old reader would ignore a name appended to
// DropItem and put the wrong book on the ground. Give this its own type.
struct DropNamedItemMessage : public MessageBase<DropNamedItemMessage>
{
  static constexpr auto kMsgType =
    std::integral_constant<char, static_cast<char>(MsgType::DropNamedItem)>{};

  template <class Archive>
  void Serialize(Archive& archive)
  {
    archive.Serialize("t", kMsgType)
      .Serialize("baseId", baseId)
      .Serialize("count", count)
      .Serialize("name", name);
  }

  uint64_t baseId = 0;
  uint32_t count = 0;
  // Decode a missing field so the mover gets their pack back on refusal.
  std::optional<std::string> name;
};
