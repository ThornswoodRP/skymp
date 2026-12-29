#pragma once
#include "MessageBase.h"
#include "MsgType.h"
#include <cstdint>
#include <optional>
#include <string>
#include <type_traits>
#include <vector>

struct HitMessage : public MessageBase<HitMessage>
{
  static constexpr auto kMsgType =
    std::integral_constant<char, static_cast<char>(MsgType::OnHit)>{};

  template <class Archive>
  void Serialize(Archive& archive)
  {
    archive.Serialize("t", kMsgType).Serialize("data", data);
  }

  struct Data
  {
    template <class Archive>
    void Serialize(Archive& archive)
    {
      archive.Serialize("aggressor", aggressor)
        .Serialize("isBashAttack", isBashAttack)
        .Serialize("isHitBlocked", isHitBlocked)
        .Serialize("isPowerAttack", isPowerAttack)
        .Serialize("isSneakAttack", isSneakAttack)
        .Serialize("projectile", projectile)
        .Serialize("source", source)
        .Serialize("target", target)
        .Serialize("killMoves", killMoves)
        .Serialize("attackEvent", attackEvent);
    }

    uint32_t aggressor = 0;
    bool isBashAttack = false;
    bool isHitBlocked = false;
    bool isPowerAttack = false;
    bool isSneakAttack = false;
    uint32_t projectile = 0;
    uint32_t source = 0;
    uint32_t target = 0;
    // Thornswood #4507. The killmoves the attacker's game judged fit for
    // this swing, in the idle tree's order, with the two conditions the
    // server owns left out (ShouldAttackKill and the KillMove global). The
    // server plays the first that fits only when the hit's death goes
    // through.
    std::optional<std::vector<uint32_t>> killMoves;
    // Thornswood #9063. The attack the blow was struck with: the event of
    // the attacker's last attack its game started (attackStart,
    // attackPowerStartForward, bashStart, attackStart1HMSwipe...), which is
    // also the attack's name among its race's attacks (RACE ATKE). The
    // server takes the attack's damage multiplier and hand from that race's
    // record. A server NPC's swing carries the event the server played.
    std::optional<std::string> attackEvent;
    // THORNSWOOD. The target raised its block just before this hit
    // (MpActor::IsBlockJustRaised). The server's own finding, never read from
    // a hit's message, so it is not serialized.
    bool isPerfectBlock = false;
    // THORNSWOOD (Thornswood #10192's shots, and the draw of a person's own).
    // How far the bow was drawn for this shot, 1 all the way. The server's
    // own, from the shot its shooter told it of (MpActor::TakeShotPower):
    // never read from a hit's message, so it is not serialized.
    float shotPower = 1.f;
  };

  Data data;
};
