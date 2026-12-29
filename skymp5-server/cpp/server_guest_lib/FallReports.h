#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <optional>

// Thornswood #8899. One pair of reliable owner messages per application of
// fall damage. A JumpLand animation and a normal health report never enter
// this pair. They can refer to a spell, a blow or no damage at all.
class FallReports
{
public:
  struct Landing
  {
    float before;
    float maximum;
  };

  struct Accepted
  {
    float health;
    double loss;
    bool staleStart;
    // A crossed server loss leaves the owner at this higher fraction until
    // the correction arrives. A second impact may already be in flight.
    std::optional<float> pendingCorrection = {};
  };

  // The two messages for each fall are adjacent on one reliable ordered
  // channel. A newer fall retires an incomplete pair. Keep its number after
  // finishing so a repeated packet cannot spend the same loss a second time.
  std::optional<Accepted> Take(uint32_t seq, std::optional<Landing> landing,
                               std::optional<float> health, float current,
                               bool refused, bool* newlyRefused = nullptr)
  {
    if (newlyRefused) *newlyRefused = false;
    // Zero is reserved. Compare on the uint32 ring so UINT32_MAX -> 1
    // starts a fresh pair while a delayed pre-wrap packet stays stale.
    if (!seq || (number && seq - number >= (uint32_t{ 1 } << 31))) {
      return {};
    }
    if (seq != number) {
      number = seq;
      follow = false;
      sawRestore = false;
      finished = false;
      start.reset();
      end.reset();
    }
    if (finished) return {};
    if (refused || landing.has_value() == health.has_value()) {
      if (newlyRefused) *newlyRefused = refused;
      Discard();
      return {};
    }

    if (landing) {
      if (!std::isfinite(landing->before) || !std::isfinite(landing->maximum) ||
          landing->before <= 0 || landing->before > landing->maximum) {
        Discard();
        return {};
      }
      if (!start) {
        start = *landing;
      }
    } else {
      if (!std::isfinite(*health) || *health < 0) {
        Discard();
        return {};
      }
      if (!end) {
        end = *health;
      }
    }
    if (!start || !end) {
      return {};
    }

    const auto beforeServerLoss = serverStart;
    Discard();
    if (*end >= start->before || !std::isfinite(current) || current <= 0 ||
        current > 1) {
      return {};
    }
    const float after = *end / start->maximum;
    const float before = start->before / start->maximum;
    const double measured =
      (static_cast<double>(start->before) - *end) / start->maximum;
    // A server hit can cross the owner's two packets. Where the client
    // has not yet seen that hit, apply only the native fall delta to the
    // remaining health. Never include the hit in the reported fall.
    if (beforeServerLoss && before <= *beforeServerLoss && before > current) {
      const double taken = std::min(measured, static_cast<double>(current));
      return Accepted{ static_cast<float>(current - taken), taken, false, after };
    }
    if (after >= current) {
      // The server already charged at least this much. There is no fall
      // to report, but the next independent loss still belongs to us.
      follow = true;
      return {};
    }

    // Bound attribution at BOTH ends. An unreported spell before landing
    // must not inflate the loss, nor can a client spend health the server
    // already took. Subtract in points first: 90/100 - 40/100 in float is
    // just under half, even though that fall took exactly 50 points.
    if (current >= before) {
      return Accepted{ after, measured, current > before };
    }
    // The server already charged a separate loss. Recover an exact half
    // only when the required starting points are an actual float sample
    // that maps back to the stored percentage (e.g. 53 -> 3). Rounding
    // the sum as a percentage would also accept 75 -> 25.000002.
    const double halfStart = *end + 0.5 * start->maximum;
    const bool exact = halfStart <= start->maximum &&
      static_cast<float>(halfStart) == halfStart &&
      static_cast<float>(halfStart) / start->maximum == current;
    const double available = exact ? 0.5
      : current - static_cast<double>(*end) / start->maximum;
    return Accepted{ after, std::min(measured, available), false };
  }

  // The first ordered decrease after a pair is a separate injury. It
  // can spend a recent restore only if the landing already included it.
  void AllowFollowUp(uint32_t seq, const Accepted& fall) noexcept
  {
    if (seq != number) return;
    follow = true;
    sawRestore = !fall.staleStart;
    // SetPercentage completed the pair. For a correction in flight, the
    // owner's next landing can start at most at the prior native endpoint.
    // An owner confirmation, restore or change of life clears this bound.
    serverStart = fall.pendingCorrection;
  }
  // Only accepted, server-originated decreases qualify. Once the owner
  // reports health, a later landing cannot reuse that earlier interval.
  void ServerHealth(float before, float after) noexcept
  {
    if (after >= before || !(after > 0.f && before <= 1.f)) {
      serverStart.reset();
    } else if (!serverStart) {
      serverStart = before;
    }
  }
  void OwnerHealth() noexcept { serverStart.reset(); }
  void Restored() noexcept
  {
    OwnerHealth();
    sawRestore = false;
  }
  enum class FollowUp { Stale, ResourcesOnly, Fresh };
  FollowUp TakeFollowUp(uint32_t seq, bool restoring) noexcept
  {
    if (!follow || seq != number) return FollowUp::Stale;
    follow = false;
    return restoring && !sawRestore ? FollowUp::ResourcesOnly : FollowUp::Fresh;
  }
  // Starting protection invalidates an unfinished pair. A completed pair
  // can still be followed by a separate loss, subject to SetPercentage's
  // current protection check. A teleport or new life revokes both.
  bool CancelPending() noexcept
  {
    OwnerHealth();
    if (finished || (!start && !end)) return false;
    Discard();
    return true;
  }
  void Discard() noexcept
  {
    OwnerHealth();
    finished = true;
    follow = false;
    sawRestore = false;
  }

private:
  uint32_t number = 0;
  bool finished = false;
  bool follow = false;
  bool sawRestore = false;
  std::optional<float> serverStart;
  std::optional<Landing> start;
  std::optional<float> end;
};
