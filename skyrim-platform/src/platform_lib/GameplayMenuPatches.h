#pragma once
#include <cstdint>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <vector>

namespace GameplayMenuPatches {
using Bytes = std::vector<std::uint8_t>;
inline void Address(Bytes& out, std::uint64_t address)
{
  for (unsigned i = 0; i < 8; ++i) out.push_back(std::uint8_t(address >> (i * 8)));
}
inline void Jump(Bytes& out, std::uint64_t target)
{
  out.insert(out.end(), { 0xff, 0x25, 0, 0, 0, 0 });
  Address(out, target);
}
inline Bytes Branch(std::uint8_t opcode, std::uintptr_t site,
                    std::uintptr_t target, std::size_t size)
{
  const auto distance = std::int64_t(target) - std::int64_t(site + 5);
  if (size < 5 || distance < std::numeric_limits<std::int32_t>::min() ||
      distance > std::numeric_limits<std::int32_t>::max())
    throw std::runtime_error("menu hook is outside its branch range");
  Bytes out(size, 0x90);
  out[0] = opcode;
  const auto relative = std::int32_t(distance);
  std::memcpy(out.data() + 1, &relative, sizeof(relative));
  return out;
}
inline Bytes Show(std::uint64_t helper, std::uint64_t resume)
{
  // Entered by JMP at a native call site with RCX/RDX and the caller's
  // 32-byte shadow space intact. CALL adds exactly the original return slot.
  Bytes out{ 0x48, 0xb8 };
  Address(out, helper);
  out.insert(out.end(), { 0xff, 0xd0, 0x83, 0xf8, 1 }); // call rax; cmp eax,1
  Jump(out, resume); // indirect JMP preserves that comparison's flags
  return out;
}
inline Bytes Background(std::uint64_t enabled, std::uint64_t resume, bool stats)
{
  // R11 is volatile but live at these non-call sites: preserve it. No CALL,
  // allocation, or C++ object access occurs here. The x64 load observes the
  // lock-free uint32 atomic published by the main-thread owner.
  Bytes out{ 0x41, 0x53, 0x49, 0xbb }; // push r11; mov r11,enabled
  Address(out, enabled);
  out.insert(out.end(), { 0x41, 0x83, 0x3b, 0, 0x41, 0x5b, 0x75,
                          std::uint8_t(stats ? 4 : 3) });
  if (stats) {
    out.insert(out.end(), { 0x83, 0x4e, 0x1c, 0x20 });
    // Replay the whole displaced comparison, including its flags.
    out.insert(out.end(), { 0x48, 0x83, 0xbe, 0xa8, 2, 0, 0, 0 });
  } else {
    out.insert(out.end(), { 0x83, 0xc8, 0x20 });
  }
  Jump(out, resume);
  return out;
}

/*
  THORNSWOOD (Thornswood #6712). A BED TAKES THE CHARACTER IN A LIVE WORLD.

  Read from SkyrimSE.exe 1.6.1170. TESFurniture's Activate (Address Library
  id 17420) asks, for the player, whether the furniture's first marker is a
  sleep marker (id 17410). When it is, the press never puts the character in
  the bed: it runs the sleep check (id 40443) and opens the Sleep/Wait
  picker (id 52490), and the game lays the character down only once the
  picker's OK starts the hours. In a live world that OK is cancelled
  (SleepWaitChoice.h: time passes for everyone), so a bed could only ever
  open a picker that cannot be used, and nobody lay down or rested. Every
  other furniture, a chair included, goes on to the game's own use of the
  furniture (id 17420+0x185: the 3rd-person keyword, combat and the
  furniture use package), which is how a character sits and how the
  exhaustion meter hears furnitureEnter.

  So in a live world a bed takes that same path: the character lies down in
  it like any furniture, and gets up the way they get off a chair. Offline,
  and for every furniture that is not a bed, the game's own branch is kept.
  The Wait key is untouched and opens the picker with its explanation.

  The window is the game's bytes from 17420+0xE7, checked whole before
  anything is written:
    mov rax,[rsi]; mov rcx,rsi; call [rax+0x380]   the press's markers
    mov rdx,rax; xor ecx,ecx; call 17410           is marker 0 a bed's
    test al,al; je +0x80                           <- the 8 bytes replaced
  The sleep branch starts right after the je, the furniture branch at its
  target.
*/
constexpr std::size_t kBedWindowOffset = 0xE7;
constexpr std::uint8_t kBedWindow[] = {
  0x48, 0x8b, 0x06, 0x48, 0x8b, 0xce, 0xff, 0x90, 0x80, 0x03, 0x00, 0x00,
  0x48, 0x8b, 0xd0, 0x33, 0xc9, 0xe8, 0x93, 0xf7, 0xff, 0xff,
  0x84, 0xc0, 0x0f, 0x84, 0x80, 0x00, 0x00, 0x00
};
constexpr std::size_t kBedMarkerCall = 0x11;  // e8 rel32 to 17410
constexpr std::size_t kBedSite = 0x16;        // test al,al
constexpr std::size_t kBedSiteSize = 8;       // through the je
constexpr std::size_t kBedSleep = 0x1e;       // the sleep branch
constexpr std::size_t kBedFurniture = 0x9e;   // the je's target

inline bool BedWindowMatches(const std::uint8_t* window)
{
  return std::memcmp(window, kBedWindow, sizeof(kBedWindow)) == 0;
}

inline std::uintptr_t BedMarkerCallTarget(std::uintptr_t window)
{
  std::int32_t relative;
  std::memcpy(&relative, reinterpret_cast<const void*>(window + kBedMarkerCall + 1),
              sizeof(relative));
  return window + kBedMarkerCall + 5 + std::intptr_t(relative);
}

inline Bytes BedPress(std::uint64_t enabled, std::uint64_t sleep,
                      std::uint64_t furniture)
{
  // Entered by JMP in place of TEST AL,AL / JE, with AL the marker answer.
  // Neither target reads flags, AL or R11; R11 is kept as the other stubs
  // keep it. No CALL, allocation, or C++ object access occurs here.
  Bytes out{ 0x84, 0xc0, 0x74, 34 };          // test al,al; je furniture
  out.insert(out.end(), { 0x41, 0x53, 0x49, 0xbb }); // push r11; mov r11,enabled
  Address(out, enabled);
  out.insert(out.end(), { 0x41, 0x83, 0x3b, 0, 0x41, 0x5b, 0x75, 14 });
  Jump(out, sleep);     // offline: the game's own sleep branch
  Jump(out, furniture); // a live world, or not a bed: lie down / sit
  return out;
}

inline Bytes StatsInput(std::uint64_t enabled, std::uint64_t resume,
                        std::uint64_t blocked)
{
  Bytes out{ 0x41, 0x53, 0x49, 0xbb };
  Address(out, enabled);
  out.insert(out.end(), { 0x41, 0x83, 0x3b, 0, 0x41, 0x5b,
                          0x75, 18, 0x84, 0xc0, 0x74, 14 });
  // Live-world UI now runs on the main thread. Bypass only this obsolete
  // worker-mode gate; offline replay TEST AL,AL and the original JNE target.
  Jump(out, blocked);
  Jump(out, resume);
  return out;
}
}
