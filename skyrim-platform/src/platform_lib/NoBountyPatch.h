#pragma once
#include <array>
#include <cstdint>
#include <cstring>

/*
  THORNSWOOD (Thornswood #10415). SKYRIM GIVES NOBODY A BOUNTY.

  Skyrim's bounty system was meant to be gone since October 2026 (Thornswood
  #502, #6718), and was only told to look away: the front plugin sets the
  seven "ignore crimes" flags on every crime faction. Read from SkyrimSE.exe
  1.6.1170, those flags (faction+0x58) are asked about in one check, Address
  Library id 37303. Stealing (37422), pickpocketing (37423), assault (37425)
  and turning into a werewolf (37428) ask it. Trespass (37427), which is also
  what breaking a lock in front of somebody is, and murder (37426) never do.

  Every crime ends in 37679, the function that charges for it. It settles
  whose crime faction it is (crime+0x60), finds the criminal (RBX), and then:

    +0x1C3  cmp rbx, [the player]; jne +0x281
    +0x1D0  only for the player: work out the amount (37680), keep it on the
            crime (+0x58), add it with ModCrimeGold (PlayerCharacter's
            virtual at +0x5B0) and show "... added to your bounty"
    +0x281  for everybody: crime+0x60 = the faction, let go of the criminal

  An NPC's crime takes that jump, so an NPC never has a bounty. Now nobody
  does: the jump is taken always. The rest of the function runs as it does
  for an NPC, so its callers still find the faction on the crime, and what
  the people around do about it (39361: who joins a fight) is not changed.

  A bounty is stored in one place, the map at PlayerCharacter+0x3F0, by
  SetCrimeGold (40638). ModCrimeGold (40639) adds through it, and so do the
  scripts' natives, the console, the move of a crime's gold to another
  faction (37554) and the gold for a jailbreak (40660). It returns at its
  entry now, so none of them can store one either. The other two writers
  cannot add: 40640 is only ever called to take an amount off, and 40653
  sets a faction's to zero. Loading a save (40540) only puts back what was
  stored when it was made. SetCrimeGold gives nothing back (no caller reads
  RAX), and it already returns at once when it is given no faction.

  This header holds what the native install and its test both use: the bytes
  the patch is sure of, and the bytes it writes.
*/
namespace NoBountyPatch {
// 37679: charge for a crime.
constexpr std::uint32_t kChargeId = 37679;
constexpr std::size_t kChargeOffset = 0x1C3;
// +0x1C3 to +0x21C on 1.6.1170: RBX the criminal, R13 the crime, R12 who
// reports it, R14 the crime faction.
constexpr std::array<std::uint8_t, 0x59> kCharge{
  0x48, 0x3b, 0x1d, 0xbe, 0xc8, 0xaa, 0x02, // cmp rbx, [the player]
  0x0f, 0x85, 0xb1, 0x00, 0x00, 0x00,       // jne +0x281
  0x49, 0x8b, 0x7d, 0x60,                   // mov rdi, [r13+0x60]
  0x41, 0x8b, 0x75, 0x04,                   // mov esi, [r13+4]
  0x49, 0x8b, 0xcd,                         // mov rcx, r13
  0xe8, 0xe0, 0x85, 0x11, 0x00,             // call 42513: what was taken
  0x44, 0x8b, 0xc8,                         // mov r9d, eax
  0x4c, 0x8b, 0xc7,                         // mov r8, rdi
  0x8b, 0xd6,                               // mov edx, esi
  0x49, 0x8b, 0xcc,                         // mov rcx, r12
  0xe8, 0x90, 0x01, 0x00, 0x00,             // call 37680: the amount
  0x0f, 0xb7, 0xf0,                         // movzx esi, ax
  0x49, 0x8b, 0xcd,                         // mov rcx, r13
  0xe8, 0xf5, 0x7f, 0x11, 0x00,             // call 42510: a violent crime?
  0x0f, 0xb6, 0xf8,                         // movzx edi, al
  0x44, 0x8b, 0xe6,                         // mov r12d, esi
  0x41, 0x89, 0x75, 0x58,                   // mov [r13+0x58], esi
  0x4c, 0x8b, 0x13,                         // mov r10, [rbx]
  0x44, 0x8b, 0xce,                         // mov r9d, esi
  0x44, 0x0f, 0xb6, 0xc0,                   // movzx r8d, al
  0x49, 0x8b, 0xd6,                         // mov rdx, r14
  0x48, 0x8b, 0xcb,                         // mov rcx, rbx
  0x41, 0xff, 0x92, 0xb0, 0x05, 0x00, 0x00  // call [r10+0x5b0]: ModCrimeGold
};
// From the window's start.
constexpr std::size_t kNotThePlayer = 0x07; // jne +0x281
constexpr std::size_t kAfterCharge = 0xBE;  // +0x281
constexpr std::array<std::uint8_t, 4> kAfterChargeBytes{
  0x4d, 0x89, 0x75, 0x60 // mov [r13+0x60], r14
};
// nop; jmp: ends where the jne ended, so its distance stays as it is.
constexpr std::array<std::uint8_t, 2> kAlways{ 0x90, 0xe9 };

// 40638: PlayerCharacter::SetCrimeGold(faction, violent, amount).
constexpr std::uint32_t kStoreId = 40638;
constexpr std::array<std::uint8_t, 0x1E> kStore{
  0x48, 0x85, 0xd2,                   // test rdx, rdx
  0x0f, 0x84, 0x2f, 0x01, 0x00, 0x00, // je to its ret
  0x48, 0x8b, 0xc4,                   // mov rax, rsp
  0x48, 0x89, 0x50, 0x10,             // mov [rax+0x10], rdx
  0x55, 0x53, 0x56,                   // push rbp; push rbx; push rsi
  0x41, 0x55, 0x41, 0x56,             // push r13; push r14
  0x48, 0x8b, 0xec,                   // mov rbp, rsp
  0x48, 0x83, 0xec, 0x40              // sub rsp, 0x40
};
constexpr std::array<std::uint8_t, 1> kReturn{ 0xc3 }; // ret

inline bool ChargeMatches(const std::uint8_t* charge)
{
  return std::memcmp(charge, kCharge.data(), kCharge.size()) == 0 &&
    std::memcmp(charge + kAfterCharge, kAfterChargeBytes.data(),
                kAfterChargeBytes.size()) == 0;
}

inline bool StoreMatches(const std::uint8_t* store)
{
  return std::memcmp(store, kStore.data(), kStore.size()) == 0;
}
}
