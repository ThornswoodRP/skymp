#pragma once
#include <array>
#include <cstdint>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <vector>

/*
  THORNSWOOD (Thornswood #8331). ONLY A PERSON'S CHARACTER OFFERS
  PICKPOCKET.

  Pickpocketing is between people only (Patrick, 26 Nov 2026, Thornswood
  #6622): a sneaking press on another person opens Skyrim's steal window over
  their pack, and a press on an NPC does nothing. The game did not know that
  rule. Sneaking while looking at any NPC of a playable race drew Skyrim's
  own "Pickpocket" over it, for a press that opens nothing.

  Read from SkyrimSE.exe 1.6.1170 (Thornswood Ops issues/8331.md has the
  bytes and how they were read). TESNPC's GetActivateText (Address Library
  id 24716) writes the Pickpocket line from 24716+0x2CC:

    mov rcx,[403521]; call 24917     the player: sneaking?   no -> +0x307
    mov rax,[rsi+0x1F8]              the actor's race
    test [race+0x108], 0x800000      race allows pickpocketing? no -> +0x307
    test [rsi+0xE8], 0x4000000       the player's teammate?     yes -> +0x307
    mov rbx,[sPickpocket]            <- the 9 bytes this patch replaces
    jmp +0x337                       write "Pickpocket" and the name

  +0x307 is where a race that cannot be pickpocketed lands: while the player
  sneaks at an actor who is not a teammate, it writes no line at all (the
  Talk line, sTalk at +0x330, is only for somebody not sneaking or a
  teammate). 24917 is named by that use: asked of the player, it opens
  Pickpocket and closes Talk for anybody but a teammate, which is what
  sneaking does in the game; the earlier reading of this function for
  Thornswood #4584 named it the same way.

  Every playable race allows pickpocketing, and an NPC and a person share
  those races, so the race cannot carry the rule, and nothing on the
  reference can either.

  So the game's own three checks stay as they are, and a fourth is added
  where all three have passed: is this actor a person's character. A
  person's character is one whose base TESModPlatform's CreateNpc made for
  an appearance (PickpocketPrompt.cpp keeps those bases). Anybody else goes
  to +0x307, exactly as an actor of a race that cannot be pickpocketed does.

  Since Thornswood #8599 (Patrick) the fourth check answers no for everyone:
  robbery is Rob on Thornswood's panel when you look at a person, and
  Skyrim's own line goes. The stub and its bytes are unchanged; only the
  answer it is given is (PickpocketPrompt.cpp, OffersPickpocketLine).

  This header holds what the native install and its test both use: the
  window of game bytes the patch is sure of, where its branches go, and the
  bytes that replace the site.
*/
namespace PickpocketPromptPatch {
using Bytes = std::vector<std::uint8_t>;

constexpr std::uint32_t kFunctionId = 24716;  // TESNPC GetActivateText
constexpr std::size_t kWindowOffset = 0x2CC;
constexpr std::array<std::uint8_t, 0x3B> kWindow{
  0x48, 0x8b, 0x0d, 0xe5, 0xd2, 0xdc, 0x02,  // mov rcx,[player]
  0xe8, 0xc8, 0xb7, 0x00, 0x00,              // call 24917
  0x84, 0xc0,                                // test al,al
  0x74, 0x2b,                                // je +0x307
  0x48, 0x8b, 0x86, 0xf8, 0x01, 0x00, 0x00,  // mov rax,[rsi+0x1F8]
  0x8b, 0x88, 0x08, 0x01, 0x00, 0x00,        // mov ecx,[rax+0x108]
  0xc1, 0xe9, 0x17,                          // shr ecx,0x17
  0xf6, 0xc1, 0x01,                          // test cl,1
  0x74, 0x16,                                // je +0x307
  0x8b, 0x86, 0xe8, 0x00, 0x00, 0x00,        // mov eax,[rsi+0xE8]
  0xc1, 0xe8, 0x1a,                          // shr eax,0x1A
  0xa8, 0x01,                                // test al,1
  0x75, 0x09,                                // jne +0x307
  0x48, 0x8b, 0x1d, 0x5b, 0xfc, 0xc4, 0x01,  // mov rbx,[sPickpocket]
  0xeb, 0x30                                 // jmp +0x337
};
// From the window's start.
constexpr std::size_t kSneakCall = 0x07;   // e8 rel32 to 24917
constexpr std::size_t kSite = 0x32;        // mov rbx,[sPickpocket]
constexpr std::size_t kSiteSize = 9;       // through the jmp to the write
constexpr std::size_t kNoLine = 0x3B;      // +0x307: what a race that cannot be pickpocketed gets
constexpr std::size_t kWrite = 0x6B;       // +0x337: the jmp's target, where the line is written

inline bool Matches(const std::uint8_t* window)
{
  return std::memcmp(window, kWindow.data(), kWindow.size()) == 0;
}

inline std::uintptr_t Relative(std::uintptr_t window, std::size_t at,
                               std::size_t displacement, std::size_t size)
{
  std::int32_t relative;
  std::memcpy(&relative,
              reinterpret_cast<const void*>(window + at + displacement),
              sizeof(relative));
  return window + at + size + std::intptr_t(relative);
}

// The call the window makes to ask whether the player sneaks (24917).
inline std::uintptr_t SneakCall(std::uintptr_t window)
{
  return Relative(window, kSneakCall, 1, 5);
}

// Where sPickpocket's text pointer is: the site's own RIP-relative load.
inline std::uintptr_t PickpocketText(std::uintptr_t window)
{
  return Relative(window, kSite, 3, 7);
}

inline void Address(Bytes& out, std::uint64_t address)
{
  for (unsigned i = 0; i < 8; ++i) {
    out.push_back(std::uint8_t(address >> (i * 8)));
  }
}

inline void Jump(Bytes& out, std::uint64_t target)
{
  out.insert(out.end(), { 0xff, 0x25, 0, 0, 0, 0 });
  Address(out, target);
}

// Entered by JMP from the site, inside GetActivateText's body: RSP is the
// function's own (16-byte aligned, as at its direct calls, with its outgoing
// 32-byte area free), RSI the actor. No volatile register is live at either
// branch target, so the helper call needs no saves. With the helper's yes it
// does what the site did (RBX = sPickpocket's text, on to the write); with
// its no it goes where a race that cannot be pickpocketed goes.
inline Bytes Stub(std::uint64_t isPerson, std::uint64_t pickpocketText,
                  std::uint64_t noLine, std::uint64_t write)
{
  Bytes out{ 0x48, 0x8b, 0xce, 0x48, 0xb8 };  // mov rcx,rsi; mov rax,isPerson
  Address(out, isPerson);
  out.insert(out.end(), { 0xff, 0xd0, 0x84, 0xc0, 0x75, 14 });  // call rax; test al,al; jne
  Jump(out, noLine);
  out.insert(out.end(), { 0x48, 0xb8 });  // mov rax,pickpocketText
  Address(out, pickpocketText);
  out.insert(out.end(), { 0x48, 0x8b, 0x18 });  // mov rbx,[rax]
  Jump(out, write);
  return out;
}

// The 9 bytes at the site: jmp stub, then nops.
inline Bytes Replacement(std::uintptr_t window, std::uintptr_t stub)
{
  const std::uintptr_t site = window + kSite;
  const auto distance = std::int64_t(stub) - std::int64_t(site + 5);
  if (distance < std::numeric_limits<std::int32_t>::min() ||
      distance > std::numeric_limits<std::int32_t>::max()) {
    throw std::runtime_error("pickpocket prompt stub is outside jump range");
  }
  Bytes out{ 0xe9 };
  const auto relative = std::int32_t(distance);
  for (unsigned i = 0; i < 4; ++i) {
    out.push_back(std::uint8_t(std::uint32_t(relative) >> (8 * i)));
  }
  out.resize(kSiteSize, 0x90);
  return out;
}
}
