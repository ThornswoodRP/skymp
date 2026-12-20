#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>

/*
  THORNSWOOD (Thornswood #8967). THE SNOW AND RAIN PASS RUNS ONLY WHEN SNOW
  OR RAIN CAN FALL.

  On 13 December 2026 Patrick's game closed eight minutes in, in Chillwind
  Depths (ChillwindDepths01, 3e908:Skyrim.esm), with a snowy sky over the
  Pale. Crash Logger: SkyrimSE.exe+14F2744 (id 107633+0x54) reading 0x49,
  called from the start of a draw group (107670) for the pass that draws the
  scene from above so falling snow stops at roofs (26175 -> 26183 -> 106921
  -> 76558). The same cave has a crash in plain Skyrim that a Nexus mod with
  1.4 million downloads exists for ("Chillwind Depths CTD Fix", mod 44249,
  "after the first cavern with spiders").

  Read from SkyrimSE.exe 1.6.1170 (the evidence is Thornswood-Ops
  issues/8967.md):

  - Every frame Main::Draw (36559+0x3A1) calls the thunk 107144, which is
    one jmp to 26175, the precipitation occlusion pass. 26175 runs when the
    sky's current or last weather has rain or snow particle data and a
    precipitation geometry exists (and an INI switch, id 370126, is on). It
    never looks at the sky's mode, so it runs indoors too: going indoors
    keeps the weather the game came in with (Sky::SetMode 26222 changes the
    mode and nothing of the weather, and Sky::Update 26229 in the interior
    mode returns before any weather or precipitation update).
  - The pass culls with a BSCullingProcess in kIgnoreMultiBounds mode: the
    rooms and portals that keep an interior's ordinary drawing to what the
    camera can see are ignored, so it collects every room of the cave below
    its camera at once.
  - Each BSOrderedNode the culling finds visible starts one draw group
    (BSOrderedNode's OnVisible 108123 takes the next group id; 76558 starts
    a group per id). Groups come from ONE static table of 512 entries (id
    415278, count id 415271), taken by lock xadd with no check that it is
    full (107670). The crashed pass was at its 513th: the slot pointer saved
    on the stack was the first byte past the table.
  - What the pass makes is a depth picture from above that only the falling
    rain and snow read. Precipitation::Update (26179) sets the intensity of
    both precipitation geometries to 0 unless the sky's mode is 3 (full, the
    outdoors) and bit 4 of its flags at +0x1DC is clear: the 14 bytes at
    26179+0x4B, kept in kSkyCheck below, are that test. Going indoors
    (SetMode with mode 1) calls 26179 once, so the snow indoors is set to 0
    and is never updated again until the sky is full.

  So indoors the game culls a whole cave from above, ignoring its rooms, for
  a picture no drawn snow reads, and a cave with more than 512 ordered alpha
  nodes in that view writes past the game's group table. The cause is the
  pass running where no precipitation can fall. The fix gives the pass the
  same rule the precipitation itself follows: 107144's jmp goes to
  OcclusionPass, which runs 26175 only when the sky is full and bit 4 is
  clear, read from the same fields the same way. Outdoors nothing changes.
  Indoors the pass's last picture stays unread; the first full-sky frame
  outdoors runs the pass again before any snow is drawn.

  This header holds what the native install and its test both use.
*/
namespace PrecipitationOcclusionPatch {

constexpr std::uint32_t kThunkId = 107144; // Main::Draw's call goes here
constexpr std::uint32_t kPassId = 26175;   // the snow and rain pass
constexpr std::uint32_t kPrecipitationUpdateId = 26179;
constexpr std::size_t kSkyCheckOffset = 0x4B; // kSkyCheck's place in 26179

// 107144 on 1.6.1170: jmp rel32 to 26175, and nothing else.
constexpr std::size_t kThunkSize = 5;
constexpr std::uint8_t kJmp = 0xe9;

// The sky's fields the precipitation reads (Sky, id 13878's singleton).
constexpr std::ptrdiff_t kSkyMode = 0x1BC;
constexpr std::ptrdiff_t kSkyFlags = 0x1DC;
constexpr std::uint32_t kSkyModeFull = 3;
constexpr std::uint8_t kSkyFlagNoPrecipitation = 4;

// 26179+0x4B to +0x67 on 1.6.1170, with RAX the sky: [rsp+0x20] ends 1 when
// the precipitation is set to nothing and 0 when it may fall.
//   cmp dword [rax+0x1BC], 3
//   jne +0x0E                    -> mov byte [rsp+0x20], 1
//   test byte [rax+0x1DC], 4
//   mov byte [rsp+0x20], 0
//   jbe +0x05                    -> past the block
//   mov byte [rsp+0x20], 1
constexpr std::array<std::uint8_t, 28> kSkyCheck{
  0x83, 0xb8, 0xbc, 0x01, 0x00, 0x00, 0x03, 0x75, 0x0e, 0xf6,
  0x80, 0xdc, 0x01, 0x00, 0x00, 0x04, 0xc6, 0x44, 0x24, 0x20,
  0x00, 0x76, 0x05, 0xc6, 0x44, 0x24, 0x20, 0x01
};

// Whether rain or snow can fall under this sky: the rule 26179 applies to
// both precipitation geometries, so the rule the pass that serves them runs
// by.
constexpr bool PrecipitationCanFall(std::uint32_t mode, std::uint8_t flags)
{
  return mode == kSkyModeFull && (flags & kSkyFlagNoPrecipitation) == 0;
}

// The same, read off a sky object's bytes.
inline bool PrecipitationCanFall(const void* sky)
{
  if (!sky) return false;
  std::uint32_t mode;
  std::uint8_t flags;
  std::memcpy(&mode, static_cast<const std::uint8_t*>(sky) + kSkyMode,
              sizeof(mode));
  std::memcpy(&flags, static_cast<const std::uint8_t*>(sky) + kSkyFlags,
              sizeof(flags));
  return PrecipitationCanFall(mode, flags);
}

// Where a jmp rel32 at `at` goes, or 0 when the bytes there are not one.
inline std::uintptr_t JmpTarget(std::uintptr_t at)
{
  const auto* jmp = reinterpret_cast<const std::uint8_t*>(at);
  if (jmp[0] != kJmp) return 0;
  std::int32_t relative;
  std::memcpy(&relative, jmp + 1, sizeof(relative));
  return at + kThunkSize + std::intptr_t(relative);
}
}
