#pragma once
#include <array>
#include <cstdint>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <vector>

/*
  THORNSWOOD (Thornswood #8574). A PERSON'S CHARACTER NEVER STARTS
  SKYRIM'S OWN COMBAT.

  What a tester saw on Main on 9 Dec 2026: after a fight with another person
  ended, the red marker on the compass and the fight music stayed on for as
  long as the two stood together. That session's log (Thornswood Ops
  issues/8574.md) names who was fighting: "enemy on you" for the other
  person's character as this game draws it (its server form a person's), at
  the moment the fight began. So the local game had put its own copy of the
  other person into Skyrim's combat against the local character.

  A copy of a person is an actor this game draws and moves to where that
  person is (keepOffsetFromActor), with a base TESModPlatform's CreateNpc
  made for their appearance. Skyrim's AI still runs on it. Its one AI
  package, DoNothing with "ignore combat" flags, was meant to keep it out of
  combat, and does not: read from SkyrimSE.exe 1.6.1170, combat starts in
  Address Library id 39359 (34 callers: hit reactions, alarms, the task
  pool's QueueStartCombat, Papyrus StartCombat), which calls 40079, which
  reads the ignore-combat flag only to skip package steps and then calls
  38561 whatever it says. 38561 is the one function that makes an actor's
  combat controller (actor+0x160) and joins it to a combat group: it is the
  only caller of the combat manager's two functions that do that (46873,
  46874). The local character counts as in combat (PlayerCharacter bit
  0xBE3 & 0x20, set in 41238) while any combat group targets it (41261 walks
  them, with no ignore-combat check), and the marker and the music follow
  that. A copy that never loses sight of its target, because it is kept
  beside the real person, never leaves its group, so they stay on.

  Nothing in a copy's combat is ever wanted: the person fights in their own
  game, and what they do reaches this game as their hits, animations and
  movement. So 38561 refuses a person's copy at its entry, the way it already
  refuses the player, the dead and an actor targeting itself (it returns
  false there, at +0x46B, and every caller takes false as "no combat"). An
  NPC, including one fighting a person's copy, starts combat exactly as
  before.

  38561, as the executable has it:

    mov r11,rsp; push rbp; push rsi     <- the 5 bytes this patch moves
    push rdi; push r12; ...; sub rsp,0x50
    ...
    movzx eax,r14b; ...; ret            a bool: true when combat started

  The 5 moved bytes end on an instruction boundary, use nothing relative to
  where they run, and nothing in the executable branches into them (all of
  .text scanned). They run unchanged in the stub, before a jump back.

  This header holds what the native install and its test both use: the
  bytes the patch is sure of, the stub, and the jump that replaces the entry.
*/
namespace PersonCombatPatch {
using Bytes = std::vector<std::uint8_t>;

constexpr std::uint32_t kFunctionId = 38561;  // Actor: start combat with a target
constexpr std::uintptr_t kFunctionRva = 0x6b6930;  // in 1.6.1170, for the test
constexpr std::array<std::uint8_t, 0x12> kPrologue{
  0x4c, 0x8b, 0xdc,              // mov r11,rsp
  0x55,                          // push rbp
  0x56,                          // push rsi
  0x57,                          // push rdi
  0x41, 0x54,                    // push r12
  0x41, 0x55,                    // push r13
  0x41, 0x56,                    // push r14
  0x41, 0x57,                    // push r15
  0x48, 0x83, 0xec, 0x50         // sub rsp,0x50
};
constexpr std::size_t kMoved = 5;  // mov r11,rsp; push rbp; push rsi

inline bool Matches(const std::uint8_t* function)
{
  return std::memcmp(function, kPrologue.data(), kPrologue.size()) == 0;
}

inline void Address(Bytes& out, std::uint64_t address)
{
  for (unsigned i = 0; i < 8; ++i) {
    out.push_back(std::uint8_t(address >> (i * 8)));
  }
}

// Entered by JMP from 38561's entry: RCX the actor, RDX its target, R8 the
// combat group, RSP as the caller left it (8 past 16-byte alignment, the
// return address on top). The four argument registers are kept around the
// call; 0x28 more bytes give the callee its 32-byte area at an aligned RSP.
// With the helper's yes it returns false to the caller; with its no it runs
// the moved bytes with every register as it was at entry, then goes on in
// 38561.
inline Bytes Stub(std::uint64_t isPersonsCopy, std::uint64_t function)
{
  Bytes out{ 0x51, 0x52, 0x41, 0x50, 0x41, 0x51,  // push rcx; push rdx; push r8; push r9
             0x48, 0x83, 0xec, 0x28,              // sub rsp,0x28
             0x48, 0xb8 };                        // mov rax,isPersonsCopy
  Address(out, isPersonsCopy);
  out.insert(out.end(), { 0xff, 0xd0,              // call rax
                          0x48, 0x83, 0xc4, 0x28,  // add rsp,0x28
                          0x41, 0x59, 0x41, 0x58,  // pop r9; pop r8
                          0x5a, 0x59,              // pop rdx; pop rcx
                          0x84, 0xc0,              // test al,al
                          0x75, std::uint8_t(kMoved + 14) });  // jne refuse
  out.insert(out.end(), kPrologue.begin(), kPrologue.begin() + kMoved);
  out.insert(out.end(), { 0xff, 0x25, 0, 0, 0, 0 });  // jmp [rip]
  Address(out, function + kMoved);
  out.insert(out.end(), { 0x31, 0xc0, 0xc3 });  // refuse: xor eax,eax; ret
  return out;
}

// The 5 bytes at the entry: jmp stub.
inline Bytes Replacement(std::uintptr_t function, std::uintptr_t stub)
{
  const auto distance = std::int64_t(stub) - std::int64_t(function + 5);
  if (distance < std::numeric_limits<std::int32_t>::min() ||
      distance > std::numeric_limits<std::int32_t>::max()) {
    throw std::runtime_error("person combat stub is outside jump range");
  }
  Bytes out{ 0xe9 };
  const auto relative = std::int32_t(distance);
  for (unsigned i = 0; i < 4; ++i) {
    out.push_back(std::uint8_t(std::uint32_t(relative) >> (8 * i)));
  }
  return out;
}
}
