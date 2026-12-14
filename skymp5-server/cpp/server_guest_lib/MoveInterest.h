#pragma once
#include "NetworkingInterface.h"
#include <cstdint>

// THORNSWOOD (Thornswood #9058). Interest management: a person far from a
// mover is passed fewer of its moves than a person beside it.
//
// Taken from upstream SkyMP pull request 2794 (InterestManager's
// SkipFactor and Transmits, with its distances and its pair hash), and
// changed in two ways for this fork:
//
// 1. Upstream picks whether a pair transmits by the server's tick number.
//    Here moves are sent when they change (Thornswood #6247), 130 ms apart
//    while something moves, and the box ticks every few milliseconds, so the
//    tick a move lands on says nothing about which move it is: a pair whose
//    mover keeps a steady pace could land on the same few ticks of every
//    window and be sent none of its moves, or all of them. This picks by the
//    move's own number instead (MpActor::NumberRelayedMove), so a recipient
//    two bands out is sent exactly one in every two of that mover's moves,
//    and never goes longer than that without one.
//
// 2. Upstream keeps full rate only inside 2048 units, saying that anything a
//    person is "realistically fighting" is that close. A bow or a spell
//    reaches much further, so a pair where either side has a weapon drawn is
//    sent every move at any distance.
//
// And as everywhere in #6247, the move a client sends once nothing changes
// any more (settled, reliable) always goes: nothing comes after it to put
// the actor right. ActionListener::RelayMove does not ask this for it.
namespace MoveInterest {

// Recipients nearer than this are sent every move: about half a chunk, or
// 29 metres. Upstream's default (interestFullRateUnits).
constexpr float kFullRateUnits = 2048.f;

// The most moves apart a recipient's moves may be. Upstream's default
// (maxInterestSkipTicks). At the client's 130 ms a moving person is still
// seen about twice a second from the far edge of the 3x3 chunks.
constexpr uint32_t kMaxSkip = 4;

// How many of a mover's moves apart this recipient's are: 1 for every move,
// 2 beyond the full-rate radius, 3 beyond twice it, 4 beyond four times it.
// `armed` is whether the mover or the recipient has a weapon drawn.
[[nodiscard]] uint32_t SkipFactor(float sqrDistance, bool armed) noexcept;

// Whether this recipient is sent the mover's move numbered `relaySeq`.
// Exactly one in every `skipFactor` consecutive numbers is sent, at a phase
// taken from the pair, so the recipients of one mover are spread over the
// window instead of all being sent the same move.
[[nodiscard]] bool Transmits(uint32_t skipFactor, uint32_t senderFormId,
                             Networking::UserId recipientUserId,
                             uint32_t relaySeq) noexcept;

}
