#pragma once
#include "MessageBase.h"
#include "MsgType.h"
#include <cstdint>
#include <type_traits>

// Thornswood #9083. The server's clock, sent to a person's game as it
// connects. The game counts on from it by elapsed time only, so every game
// shows the same hour (GameClock.h, in UTC hours) whatever its own PC clock
// says.
struct GameClockMessage : public MessageBase<GameClockMessage>
{
  static constexpr auto kMsgType =
    std::integral_constant<char, static_cast<char>(MsgType::GameClock)>{};

  template <class Archive>
  void Serialize(Archive& archive)
  {
    archive.Serialize("t", kMsgType).Serialize("unixMs", unixMs).Serialize("rate", rate);
  }

  // Milliseconds since 1970-01-01 UTC on the server's clock when it was sent
  uint64_t unixMs = 0;
  uint32_t rate = 1;
};
