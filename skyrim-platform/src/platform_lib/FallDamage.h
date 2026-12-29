#pragma once

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <vector>

// Thornswood #8899. In 1.6.1170 the move-finish path calls the damage
// routine. A ragdoll jumps to it instead. Both sites are AFTER calculation
// of falling damage, which other plugins can change. Leave that calculation
// and all the other callers of the damage routine alone.
namespace FallDamage {
constexpr std::uint32_t kDamage = 37335;
constexpr std::uint32_t kMoveFinish = 37998;
constexpr std::uint32_t kMoveOffset = 0xc7;
constexpr std::uint32_t kRagdoll = 37336;
constexpr std::uint32_t kRagdollOffset = 0x53;

inline bool Matches(const std::uint8_t* call, std::uintptr_t move,
                    const std::uint8_t* jump, std::uintptr_t ragdoll,
                    std::uintptr_t target)
{
  auto destination = [](const std::uint8_t* code, std::uintptr_t site) {
    std::int32_t offset;
    std::memcpy(&offset, code + 1, sizeof(offset));
    return site + 5 + static_cast<std::intptr_t>(offset);
  };
  return call[0] == 0xe8 && jump[0] == 0xe9 &&
    destination(call, move) == target && destination(jump, ragdoll) == target;
}

struct Loss
{
  float before;
  float after;
  float maximum;
};

// The game thread measures one application at a time. The script thread
// gets just the numbers, never the actor. A load can interrupt an application
// or the delivery of a batch. Never hold the lock across game or JS calls.
class Queue
{
public:
  template <class Maximum, class Health, class Dead, class Original>
  bool Apply(bool player, Maximum maximum, Health health, Dead dead,
             Original original)
  {
    if (!player) {
      return original();
    }
    const auto world = generation.load();
    const float maxHealth = maximum();
    const float before = health();
    const bool result = original();
    if (world != generation.load() || !std::isfinite(maxHealth) ||
        maxHealth <= 0 || !std::isfinite(before) || before <= 0) {
      return result;
    }
    const float after = dead() ? 0.f : health();
    if (std::isfinite(after)) {
      const Loss loss{ std::min(before, maxHealth),
                       std::clamp(after, 0.f, maxHealth), maxHealth };
      if (loss.before > loss.after) {
        std::lock_guard lock(mutex);
        if (world == generation.load()) {
          pending.push_back(loss);
        }
      }
    }
    return result;
  }

  void Clear()
  {
    std::lock_guard lock(mutex);
    ++generation;
    pending.clear();
  }

  template <class Notify> void Send(Notify notify)
  {
    std::vector<Loss> batch;
    std::uint64_t world;
    {
      std::lock_guard lock(mutex);
      world = generation.load();
      batch.swap(pending);
    }
    for (const auto& loss : batch) {
      if (world != generation.load()) {
        break;
      }
      notify(loss);
    }
  }

private:
  std::mutex mutex;
  std::atomic<std::uint64_t> generation{ 0 };
  std::vector<Loss> pending;
};
}
