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

  On 13 December 2026 a tester on Main pressed a dungeon's entrance, a load
  door with no opening animation ("Passage", base 31897). The server showed
  Thornswood's dungeon panel instead of taking them in, they pressed Turn
  Back, and the screen stayed black until they quit. Their game's own log:
  the Fader Menu opened at 16:33:18.196, the press reached the scripts at
  18.681 ("blocked yes": the client blocks every door so the server answers
  it), Turn Back let go of the panel at 25.333, and the Fader Menu never
  closed. Pressing Enter on the same panel worked every time, because the
  server's teleport opens the Loading Menu, which ends the fade.

  Read from SkyrimSE.exe 1.6.1170: a door's open (BGSOpenCloseForm, Address
  Library id 17926) checks the press is the player's, then:

    +0x60  test byte [rsi+0x28], 2     the door is automatic?   yes -> +0xDE
    +0x66  call 39451 on the player    already fading?          yes -> +0xDE
    +0x7D  make a NormalDoorFadeCallback, call 52848: fade to black over
           0.4 seconds and run the callback once black (+0x7D to +0xDD)
    +0xDE  call 17924 with the door and the reference: the step the
           callback runs, without a fade

  The fade belongs to a teleport the game does itself: it holds the screen
  black for the load that follows. A blocked door is one the game does not
  teleport through. The press goes to the server, which may refuse it, and
  when it accepts it sends its own teleport with its own loading screen. So
  for a blocked door the fade waits for a teleport that only the server can
  make, and a refusal leaves it up for good. Doors with an opening animation
  never reach this fade while blocked, which is why the tester's iron doors
  turned back cleanly.

  So the step the game takes for an automatic door is taken for a blocked
  one too: +0xDE, the same call the fade's callback would make, at once. The
  press reaches the server 0.4 seconds sooner and nothing is left black. A
  door that is not blocked (a locked one, which Skyrim keeps until it is
  picked) fades as it always did.

  This header holds what the native install and its test both use: the
  window of game bytes the patch is sure of, where its branches land, and
  the bytes that replace the automatic door test.
*/
namespace DoorFadePatch {
using Bytes = std::vector<std::uint8_t>;

constexpr std::uint32_t kFunctionId = 17926;      // BGSOpenCloseForm open
constexpr std::uint32_t kFadeStateId = 39451;     // the player's fade state
constexpr std::uint32_t kNoFadeStepId = 17924;    // what the fade's callback runs
constexpr std::size_t kWindowOffset = 0x60;

// 17926+0x60 to +0xF7 on 1.6.1170. RSI is the door's BGSOpenCloseForm, RBX
// the door reference, and the reference's handle is at [rsp+0x38].
constexpr std::array<std::uint8_t, 0x97> kWindow{
  0xf6, 0x46, 0x28, 0x02,                    // test byte [rsi+0x28], 2
  0x75, 0x78,                                // jne +0xDE: automatic, no fade
  0x48, 0x8b, 0x05, 0x4b, 0x8d, 0xf0, 0x02,  // mov rax, [player]
  0x48, 0x8b, 0x88, 0xf8, 0x00, 0x00, 0x00,  // mov rcx, [rax+0xF8]
  0xe8, 0x87, 0xcc, 0x46, 0x00,              // call 39451
  0x85, 0xc0,                                // test eax, eax
  0x75, 0x61,                                // jne +0xDE: fading already
  // +0x7D: the fade, its callback made and handed to 52848
  0x8d, 0x48, 0x20, 0xe8, 0x3b, 0xd5, 0xe9, 0xff, 0x48, 0x89, 0x44, 0x24,
  0x48, 0x48, 0x8b, 0xd0, 0x48, 0x85, 0xc0, 0x74, 0x25, 0xc7, 0x40, 0x08,
  0x00, 0x00, 0x00, 0x00, 0x48, 0x8d, 0x05, 0x88, 0x09, 0x52, 0x01, 0x48,
  0x89, 0x02, 0x48, 0x8d, 0x86, 0x78, 0xff, 0xff, 0xff, 0x48, 0x89, 0x42,
  0x10, 0x8b, 0x44, 0x24, 0x38, 0x89, 0x42, 0x18, 0xeb, 0x02, 0x33, 0xd2,
  0xf3, 0x0f, 0x10, 0x15, 0xdf, 0x98, 0xd5, 0x01, 0xf3, 0x0f, 0x10, 0x05,
  0xef, 0x98, 0xd5, 0x01, 0xe8, 0xa2, 0x81, 0x6f, 0x00, 0x48, 0x8b, 0x5c,
  0x24, 0x30, 0x48, 0x8b, 0x74, 0x24, 0x40, 0x48, 0x83, 0xc4, 0x20, 0x5f,
  0xc3,
  // +0xDE: no fade, the callback's step at once
  0x8b, 0x44, 0x24, 0x38,                    // mov eax, [rsp+0x38]
  0x48, 0x8d, 0x8e, 0x78, 0xff, 0xff, 0xff,  // lea rcx, [rsi-0x88]: the door
  0x48, 0x8d, 0x54, 0x24, 0x48,              // lea rdx, [rsp+0x48]
  0x89, 0x44, 0x24, 0x48,                    // mov [rsp+0x48], eax
  0xe8, 0xd9, 0xfa, 0xff, 0xff               // call 17924
};
// From the window's start.
constexpr std::size_t kSite = 0x00;           // the automatic door test
constexpr std::size_t kSiteSize = 6;          // test and its jne
constexpr std::size_t kFadeCheck = 0x06;      // where a door that is not automatic goes on
constexpr std::size_t kFadeStateCall = 0x14;  // e8 rel32 to 39451
constexpr std::size_t kNoFade = 0x7E;         // +0xDE
constexpr std::size_t kNoFadeStepCall = 0x92; // e8 rel32 to 17924

inline bool Matches(const std::uint8_t* window)
{
  return std::memcmp(window, kWindow.data(), kWindow.size()) == 0;
}

// Where an e8 rel32 call in the window goes, or 0 when it is not a call.
inline std::uintptr_t CallTarget(std::uintptr_t window, std::size_t at)
{
  const auto* call = reinterpret_cast<const std::uint8_t*>(window + at);
  if (call[0] != 0xe8) return 0;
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

// Entered by JMP from the site, inside the door open's body: RSP is the
// function's own (16-byte aligned, as at its direct calls, with its outgoing
// 32-byte area free), RSI the door's form and RBX the door reference. No
// volatile register is live at either branch target and neither reads the
// flags, so the helper call needs no saves. The game's own test comes
// first; a door that is not automatic then asks the helper whether its
// reference waits for the server, and takes the no-fade branch on yes.
inline Bytes Stub(std::uint64_t waitsForServer, std::uint64_t fadeCheck,
                  std::uint64_t noFade)
{
  Bytes out{
    0xf6, 0x46, 0x28, 0x02,  // test byte [rsi+0x28], 2
    0x75, 0x21,              // jne noFade
    0x48, 0x8b, 0xcb,        // mov rcx, rbx
    0x48, 0xb8               // mov rax, waitsForServer
  };
  Address(out, waitsForServer);
  out.insert(out.end(), {
    0xff, 0xd0,              // call rax
    0x84, 0xc0,              // test al, al
    0x75, 0x0e,              // jne noFade
    0xff, 0x25, 0, 0, 0, 0   // jmp [fadeCheck]
  });
  Address(out, fadeCheck);
  out.insert(out.end(), { 0xff, 0x25, 0, 0, 0, 0 });  // noFade: jmp [noFade]
  Address(out, noFade);
  return out;
}

// The 6 bytes at the site: jmp stub, then a nop nothing reaches.
inline Bytes Replacement(std::uintptr_t window, std::uintptr_t stub)
{
  const std::uintptr_t site = window + kSite;
  const auto distance = std::int64_t(stub) - std::int64_t(site + 5);
  if (distance < std::numeric_limits<std::int32_t>::min() ||
      distance > std::numeric_limits<std::int32_t>::max()) {
    throw std::runtime_error("door fade stub is outside jump range");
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
