#pragma once

#include "NetworkingInterface.h"
#include <cstdint>
#include <chrono>
#include <unordered_map>

class MpActor;
class PartOne;
struct UpdateMovementMessage;

// A live session owns at most one physical horse. Reservations are deliberately
// transient and fenced to both actors' process-local runtime identities.
class MountAuthority
{
public:
  bool Begin(PartOne& server, MpActor& rider, MpActor& horse);
  bool Confirm(PartOne& server, MpActor& rider, uint32_t horseId);
  void Release(PartOne& server, uint32_t riderId);
  void Tick(PartOne& server);
  bool HoldsHorse(uint32_t horseId) const;
  bool IsMounted(uint32_t riderId) const;
  uint32_t HorseFor(uint32_t riderId) const;
  bool CanAttack(const MpActor& actor) const;
  bool EnabledHorse(const MpActor& actor) const;
  // The horse's own place, from the game of the person riding it. False when
  // the move is not of the horse this rider holds.
  bool UpdateHorse(PartOne& server, MpActor& rider, Networking::UserId userId,
                   const UpdateMovementMessage& movement);

private:
  struct Reservation
  {
    uint32_t horseId;
    uint64_t riderRuntime;
    uint64_t horseRuntime;
    bool confirmed = false;
    bool wasServerControlled = false;
    std::chrono::steady_clock::time_point deadline;
  };
  std::unordered_map<uint32_t, Reservation> riders;
};
