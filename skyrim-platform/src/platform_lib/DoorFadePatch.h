#pragma once
#include <array>
#include <cstdint>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <vector>

/*
  THORNSWOOD (Thornswood #8996). A DOOR THE SERVER ANSWERS STARTS NO FADE OF
  ITS OWN.

  A cave mouth or a passage ("Passage", base 31897) is an automatic door:
  walking up to it is the press. On 23 December 2026 the log of a session on
  Dev has it twice. The Fader Menu opened at 23:28:21.093, the press reached
  the scripts at 21.647 ("blocked yes": the client blocks every door so the
  server answers it) and the server put up Thornswood's dungeon panel. The
  panel was left at 31.895, and the character could not move or jump until a
  staff teleport at 23:30:29, whose load closed the Fader Menu.

  Read from SkyrimSE.exe 1.6.1170. An automatic door's model carries a
  distance check with two circles around it, and Address Library id 17933
  runs each time the player crosses one. Going into the inner one:

    +0x117  make the door's handle
    +0x124  hide the other menus, make an AutoDoorFadeCallback (vtable
            189680) holding the handle, call 52848: fade to black, and run
            the callback once black
    +0x178  go on with the door's line on the screen

  The callback (17967) writes the handle to PlayerCharacter+0x7E0, and the
  player's next update (40447) presses that door. So the fade is up before
  anything asks whether the door may be used, and it holds the screen and the
  character for the load that follows. A blocked door is one the game does
  not go through by itself: TESObjectREFR::Activate (19796) stops at the
  block, the press goes to the server, and only a teleport from the server
  brings a load. A refusal, or a panel somebody turns back from, brings none,
  and the fade stays for good.

  So for a blocked door the press is made and the fade is not: the helper
  writes the handle where the callback would, and the game goes on at +0x178.
  When the server lets somebody in, its teleport has its own loading screen.
  A door that is not blocked (a locked one, which Skyrim keeps until it is
  picked) fades as it always did.

  The first fix for #8996 changed the fade in BGSOpenCloseForm's open
  (17926), which runs only after a press got through, so a blocked door never
  reached it and nothing changed in the game. It is gone.

  This header holds what the native install and its test both use: the window
  of game bytes the patch is sure of, where its branches land, and the bytes
  that replace the first of them.
*/
namespace DoorFadePatch {
using Bytes = std::vector<std::uint8_t>;

constexpr std::uint32_t kFunctionId = 17933; // the player crosses a circle
constexpr std::uint32_t kHandleId = 19846;   // makes a reference's handle
constexpr std::uint32_t kFadeId = 52848;     // fade, then run a callback
constexpr std::size_t kWindowOffset = 0x117;

// 17933+0x117 to +0x180 on 1.6.1170. RBX is the door reference.
constexpr std::array<std::uint8_t, 0x69> kWindow{
  0x48, 0x8d, 0x54, 0x24, 0x68, // lea rdx, [rsp+0x68]
  0x48, 0x8b, 0xcb,             // mov rcx, rbx
  0xe8, 0xac, 0x0a, 0x07, 0x00, // call 19846: the door's handle
  // +0x124: other menus hidden, the callback made, the fade started
  0x48, 0x8b, 0x0d, 0xe5, 0x79, 0xe7, 0x01, 0xe8, 0x10, 0x66, 0xd2, 0x00, 0x33,
  0xc9, 0xe8, 0x79, 0xf3, 0x6c, 0x00, 0x8d, 0x4d, 0x17, 0xe8, 0xd1, 0xcc, 0xe9,
  0xff, 0x48, 0x8b, 0xd0, 0x48, 0x89, 0x44, 0x24, 0x38, 0x48, 0x85, 0xc0, 0x74,
  0x1a, 0xc7, 0x40, 0x08, 0x00, 0x00, 0x00, 0x00, 0x48, 0x8d, 0x05, 0x36, 0x01,
  0x52, 0x01, 0x48, 0x89, 0x02, 0x8b, 0x44, 0x24, 0x68, 0x89, 0x42, 0x10, 0xeb,
  0x02, 0x33, 0xd2, 0x0f, 0x57, 0xd2, 0xf3, 0x0f, 0x10, 0x05, 0x65, 0x90, 0xd5,
  0x01, 0xe8, 0x48, 0x79, 0x6f, 0x00, // call 52848: the fade
  // +0x178: after the fade is asked for
  0x48, 0x8b, 0xcb,            // mov rcx, rbx
  0xe8, 0x20, 0xba, 0x07, 0x00 // call 20216
};
// From the window's start.
constexpr std::size_t kSite = 0x00;       // lea rdx, [rsp+0x68]
constexpr std::size_t kSiteSize = 5;      // the whole instruction
constexpr std::size_t kFade = 0x05;       // where a door that fades goes on
constexpr std::size_t kHandleCall = 0x08; // e8 rel32 to 19846
constexpr std::size_t kFadeCall = 0x5C;   // e8 rel32 to 52848
constexpr std::size_t kNoFade = 0x61;     // +0x178

// AutoDoorFadeCallback's run, and the write in it the helper makes instead:
// mov [rbp+0x7E0], eax, with RBP the player and EAX the door's handle.
constexpr std::uint32_t kCallbackId = 17967;
constexpr std::size_t kCallbackWriteOffset = 0xAE;
constexpr std::array<std::uint8_t, 6> kCallbackWrite{ 0x89, 0x85, 0xe0,
                                                      0x07, 0x00, 0x00 };
constexpr std::size_t kPressedDoor = 0x7E0; // on PlayerCharacter

inline bool Matches(const std::uint8_t* window)
{
  return std::memcmp(window, kWindow.data(), kWindow.size()) == 0;
}

inline bool CallbackMatches(const std::uint8_t* write)
{
  return std::memcmp(write, kCallbackWrite.data(), kCallbackWrite.size()) == 0;
}

// Where an e8 rel32 call in the window goes, or 0 when it is not a call.
inline std::uintptr_t CallTarget(std::uintptr_t window, std::size_t at)
{
  const auto* call = reinterpret_cast<const std::uint8_t*>(window + at);
  if (call[0] != 0xe8)
    return 0;
  std::int32_t relative;
  std::memcpy(&relative, call + 1, sizeof(relative));
  return window + at + 5 + std::intptr_t(relative);
}

inline void Address(Bytes& out, std::uint64_t address)
{
  for (unsigned i = 0; i < 8; ++i) {
    out.push_back(std::uint8_t(address >> (i * 8)));
  }
}

// Entered by JMP from the site, inside 17933's body: RSP is the function's
// own (16-byte aligned, as at its direct calls, with its outgoing 32-byte
// area free) and RBX the door reference. The game sets every volatile
// register it reads at either branch target, so the helper call needs no
// saves. The helper says whether the door waits for the server, and has made
// the press when it does. The game's own instruction runs for the rest.
inline Bytes Stub(std::uint64_t pressedForServer, std::uint64_t fade,
                  std::uint64_t noFade)
{
  Bytes out{
    0x48, 0x8b, 0xcb, // mov rcx, rbx
    0x48, 0xb8        // mov rax, pressedForServer
  };
  Address(out, pressedForServer);
  out.insert(out.end(),
             {
               0xff, 0xd0,                   // call rax
               0x84, 0xc0,                   // test al, al
               0x75, 0x13,                   // jne noFade
               0x48, 0x8d, 0x54, 0x24, 0x68, // lea rdx, [rsp+0x68]
               0xff, 0x25, 0, 0, 0, 0        // jmp [fade]
             });
  Address(out, fade);
  out.insert(out.end(), { 0xff, 0x25, 0, 0, 0, 0 }); // noFade: jmp [noFade]
  Address(out, noFade);
  return out;
}

// The 5 bytes at the site: jmp stub.
inline Bytes Replacement(std::uintptr_t window, std::uintptr_t stub)
{
  const std::uintptr_t site = window + kSite;
  const auto distance = std::int64_t(stub) - std::int64_t(site + kSiteSize);
  if (distance < std::numeric_limits<std::int32_t>::min() ||
      distance > std::numeric_limits<std::int32_t>::max()) {
    throw std::runtime_error("door fade stub is outside jump range");
  }
  Bytes out{ 0xe9 };
  const auto relative = std::int32_t(distance);
  for (unsigned i = 0; i < 4; ++i) {
    out.push_back(std::uint8_t(std::uint32_t(relative) >> (8 * i)));
  }
  return out;
}
}
