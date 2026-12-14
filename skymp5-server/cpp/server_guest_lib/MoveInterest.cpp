#include "MoveInterest.h"

#include <algorithm>

namespace MoveInterest {

namespace {

constexpr float kSqrFull = kFullRateUnits * kFullRateUnits;

// Upstream's splitmix64-style mix of the pair (InterestManager.cpp, MixPair).
// Only has to spread phases evenly over a window of at most kMaxSkip.
[[nodiscard]] uint64_t MixPair(uint32_t senderFormId,
                               Networking::UserId recipientUserId) noexcept
{
  uint64_t h = (static_cast<uint64_t>(senderFormId) << 16) |
    static_cast<uint64_t>(recipientUserId);
  h ^= h >> 30;
  h *= 0xbf58476d1ce4e5b9ULL;
  h ^= h >> 27;
  h *= 0x94d049bb133111ebULL;
  h ^= h >> 31;
  return h;
}

}

uint32_t SkipFactor(float sqrDistance, bool armed) noexcept
{
  if (armed || !(sqrDistance > kSqrFull)) {
    return 1;
  }
  // One step per doubling of the full-rate radius; squared, so no root.
  uint32_t skip = 2;
  if (sqrDistance > kSqrFull * 4.f) {
    skip = 3;
  }
  if (sqrDistance > kSqrFull * 16.f) {
    skip = 4;
  }
  return std::min(skip, kMaxSkip);
}

bool Transmits(uint32_t skipFactor, uint32_t senderFormId,
               Networking::UserId recipientUserId, uint32_t relaySeq) noexcept
{
  if (skipFactor <= 1) {
    return true;
  }
  const uint32_t phase =
    static_cast<uint32_t>(MixPair(senderFormId, recipientUserId) % skipFactor);
  return relaySeq % skipFactor == phase;
}

}
