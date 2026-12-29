#pragma once
#include "ChangeValuesMessage.h"
#include "MessageBase.h"
#include "MsgType.h"
#include <cstdint>
#include <type_traits>

// Thornswood #8899. The player's game measures the two sides of one native
// fall-damage call in points. Neither half is a generic health update.
// Keeping these separate from ChangeValues also keeps its layout unchanged
// inside a DeathStateContainer, including for older clients.
struct FallLandingMessage : public MessageBase<FallLandingMessage>
{
  static constexpr auto kMsgType =
    std::integral_constant<char, static_cast<char>(MsgType::FallLanding)>{};

  template <class Archive>
  void Serialize(Archive& archive)
  {
    archive.Serialize("t", kMsgType)
      .Serialize("idx", idx)
      .Serialize("seq", seq)
      .Serialize("teleportSeq", teleportSeq)
      .Serialize("before", before)
      .Serialize("maximum", maximum);
  }

  uint32_t idx = 0;
  uint32_t seq = 0;
  uint32_t teleportSeq = 0;
  float before = 0;
  float maximum = 0;
};

struct FallHealthMessage : public MessageBase<FallHealthMessage>
{
  static constexpr auto kMsgType =
    std::integral_constant<char, static_cast<char>(MsgType::FallHealth)>{};

  template <class Archive>
  void Serialize(Archive& archive)
  {
    archive.Serialize("t", kMsgType)
      .Serialize("idx", idx)
      .Serialize("seq", seq)
      .Serialize("teleportSeq", teleportSeq)
      .Serialize("after", after);
  }

  uint32_t idx = 0;
  uint32_t seq = 0;
  uint32_t teleportSeq = 0;
  float after = 0;
};

// An old cell or a loading frame can inflict a fall that does not belong
// to the new position. Ask for the owner's current health, without sending
// an old sample and without opening or consuming a fall report.
struct FallResyncMessage : public MessageBase<FallResyncMessage>
{
  static constexpr auto kMsgType =
    std::integral_constant<char, static_cast<char>(MsgType::FallResync)>{};

  template <class Archive>
  void Serialize(Archive& archive)
  {
    archive.Serialize("t", kMsgType)
      .Serialize("idx", idx)
      .Serialize("teleportSeq", teleportSeq);
  }

  uint32_t idx = 0;
  uint32_t teleportSeq = 0;
};

// A separate loss can happen before the next frame. Carry the first
// such sample in reliable order after its landing. It can never start or
// complete a fall. The normal ChangeValues and death packet stay unchanged.
struct AfterFallValuesMessage : public MessageBase<AfterFallValuesMessage>
{
  static constexpr auto kMsgType =
    std::integral_constant<char, static_cast<char>(MsgType::AfterFallValues)>{};

  template <class Archive>
  void Serialize(Archive& archive)
  {
    archive.Serialize("t", kMsgType)
      .Serialize("idx", idx)
      .Serialize("seq", seq)
      .Serialize("data", data);
  }

  uint32_t idx = 0;
  uint32_t seq = 0;
  ChangeValuesMessage::Data data;
};
