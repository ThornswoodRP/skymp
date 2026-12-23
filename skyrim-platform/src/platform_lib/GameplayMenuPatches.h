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

/*
  THORNSWOOD (Thornswood #8997). A MOVEMENT KEY GETS YOU UP OUT OF BED, AS E
  DOES. Patrick, 13 Dec 2026: "a movement key gets you out of bed as well as
  E".

  Read from SkyrimSE.exe 1.6.1170 (the in-memory image of One's 29 Sep crash
  snapshot, /mnt/project-files/8574/re). The player's update (Address
  Library id 40447) stands the character up from furniture when a movement
  key is held: at 40447+0x625, not on a mount (id 17965), when the sit/sleep
  state (actor +0xC8, bits 14-17) is exactly 3, sitting, and PlayerControls'
  move vector is not zero, it activates the furniture the character is in
  (id 19796). TESFurniture's Activate (17420) answers an activation by an
  actor whose sit/sleep state is not 0 with the actor's
  InitiateGetUpPackage (PlayerCharacter vtable +0x6F0, id 40487), which is
  also what E does: E activates the same furniture. A bed (#6712) lays the
  character down in state 7, sleeping, which that compare leaves out, so
  only E got them up.

  So in a live world the compare takes 7 as well as 3: the state is masked
  with 0x2C000 instead of 0x3C000, which turns 7 (0x1C000) into 3 (0xC000)
  and no other state into 3 (4, 5, 6 and 8 to 15 keep a bit 3 lacks, or lose
  one it has). A movement key then activates the bed the way it activates a
  chair. Offline the game's own compare is kept.

  The window is the game's bytes from 40447+0x625, checked whole before
  anything is written:
    mov rcx,rsi; call 17965; test al,al; jne +0xB1   on a mount: skip
    mov eax,[rsi+0xC8]
    and eax,0x3C000; cmp eax,0xC000                  <- the 10 bytes replaced
    jne +0x9B                                        not sitting: skip
*/
constexpr std::size_t kGetUpOffset = 0x625;
constexpr std::uint8_t kGetUpWindow[] = {
  0x48, 0x8b, 0xce, 0xe8, 0xe3, 0xd5, 0xb4, 0xff, 0x84, 0xc0,
  0x0f, 0x85, 0xb1, 0x00, 0x00, 0x00,
  0x8b, 0x86, 0xc8, 0x00, 0x00, 0x00,
  0x25, 0x00, 0xc0, 0x03, 0x00, 0x3d, 0x00, 0xc0, 0x00, 0x00,
  0x0f, 0x85, 0x9b, 0x00, 0x00, 0x00
};
constexpr std::size_t kGetUpMountCall = 0x03;  // e8 rel32 to 17965
constexpr std::size_t kGetUpSite = 0x16;       // and eax,0x3C000
constexpr std::size_t kGetUpSiteSize = 10;     // through the cmp
constexpr std::size_t kGetUpResume = 0x20;     // the jne

inline bool GetUpWindowMatches(const std::uint8_t* window)
{
  return std::memcmp(window, kGetUpWindow, sizeof(kGetUpWindow)) == 0;
}

inline std::uintptr_t GetUpMountCallTarget(std::uintptr_t window)
{
  std::int32_t relative;
  std::memcpy(&relative, reinterpret_cast<const void*>(window + kGetUpMountCall + 1),
              sizeof(relative));
  return window + kGetUpMountCall + 5 + std::intptr_t(relative);
}

inline Bytes GetUpOnMove(std::uint64_t enabled, std::uint64_t resume)
{
  // Entered by JMP in place of AND EAX,0x3C000 / CMP EAX,0xC000, with EAX
  // the actor's state word. The JNE at resume reads only the compare's
  // flags, and EAX is loaded again before it is next read on either branch.
  // R11 is kept as the other stubs keep it. No CALL, allocation, or C++
  // object access occurs here.
  Bytes out{ 0x25, 0x00, 0xc0, 0x03, 0x00 };          // and eax,0x3C000
  out.insert(out.end(), { 0x41, 0x53, 0x49, 0xbb }); // push r11; mov r11,enabled
  Address(out, enabled);
  out.insert(out.end(), { 0x41, 0x83, 0x3b, 0, 0x41, 0x5b, 0x74, 5 }); // offline: the game's
  out.insert(out.end(), { 0x25, 0x00, 0xc0, 0x02, 0x00 }); // and eax,0x2C000: 7 reads as 3
  out.insert(out.end(), { 0x3d, 0x00, 0xc0, 0x00, 0x00 }); // cmp eax,0xC000
  Jump(out, resume); // indirect JMP preserves the comparison's flags
  return out;
}

/*
  THORNSWOOD (Thornswood #9545). A MENU THAT TAKES THE KEYS KEEPS THEM FROM THE
  CHARACTER.

  Read from SkyrimSE.exe 1.6.1170 (the in-memory image, as above). ControlMap
  (id 68542) names each press from the topmost menu's own list of keys and,
  when that list has no line for the key, from the list under it, down to the
  world's. The inventory has no line for the mouse wheel, so the wheel arrives
  as the world's "Zoom In" and "Zoom Out". PlayerControls (id 42338) hands
  every press to the character's handlers: the camera (id 50905 and 50906),
  jump, sneak, shout and the rest. What kept them from acting on a menu's keys
  was one line at its top, "leave when UI's count of pausing menus is not
  zero". In a live world no menu pauses, so that count stays zero and the
  handlers act on every key the menu has no line for.

  So while a menu stands open that would have paused the game, a handler is
  passed over the way the game passes over one whose input is switched off,
  the test this replaces. A key being let go still reaches it: somebody who
  opens a menu while holding a key must not find it held for good afterwards.
  The rest of the function runs, so a character who was walking by himself
  (Auto-Move) keeps walking, as the world does.

  The window is the game's bytes from 42338+0x204, checked whole before
  anything is written:
    mov rsi,[rbx]                                  the handler
    cmp byte [rsi+8],0; je +0xB4                   <- the 10 bytes replaced
    mov rax,[rsi]; mov rdx,r14; mov rcx,rsi; call [rax+8]   CanProcess
  R14 is the input event: its kind is at +0xC (0 is a button, the wheel
  included) and a button's value at +0x28 (0 is a key let go).
*/
constexpr std::size_t kControlsOffset = 0x204;
constexpr std::uint8_t kControlsWindow[] = {
  0x48, 0x8b, 0x33,
  0x80, 0x7e, 0x08, 0x00, 0x0f, 0x84, 0xb4, 0x00, 0x00, 0x00,
  0x48, 0x8b, 0x06, 0x49, 0x8b, 0xd6, 0x48, 0x8b, 0xce, 0xff, 0x50, 0x08
};
constexpr std::size_t kControlsSite = 0x03;      // cmp byte [rsi+8],0
constexpr std::size_t kControlsSiteSize = 10;    // through the je
constexpr std::size_t kControlsAsk = 0x0d;       // ask the handler
constexpr std::size_t kControlsPassOver = 0xc1;  // the je's target

inline bool ControlsWindowMatches(const std::uint8_t* window)
{
  return std::memcmp(window, kControlsWindow, sizeof(kControlsWindow)) == 0;
}

inline Bytes ControlsUnderMenu(std::uint64_t menuTakesKeys, std::uint64_t ask,
                               std::uint64_t passOver)
{
  // Entered by JMP in place of CMP BYTE [RSI+8],0 / JE, with RSI the handler
  // and R14 the event. Neither target reads the flags. R11 is kept as the
  // other stubs keep it. No CALL, allocation, or C++ object access occurs here.
  Bytes out{ 0x80, 0x7e, 0x08, 0x00, 0x74, 48 };      // switched off: pass over
  out.insert(out.end(), { 0x41, 0x53, 0x49, 0xbb }); // push r11; mov r11,menuTakesKeys
  Address(out, menuTakesKeys);
  out.insert(out.end(), { 0x41, 0x83, 0x3b, 0, 0x41, 0x5b, 0x74, 14 }); // no menu: ask
  out.insert(out.end(), { 0x41, 0x83, 0x7e, 0x0c, 0x00, 0x75, 21 }); // not a button: pass over
  out.insert(out.end(), { 0x41, 0x83, 0x7e, 0x28, 0x00, 0x75, 14 }); // not let go: pass over
  Jump(out, ask);
  Jump(out, passOver);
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
