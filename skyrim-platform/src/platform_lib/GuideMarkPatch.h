#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>

/*
  THORNSWOOD (Thornswood #10549). CLAIRVOYANCE POINTS AT YOUR OWN MAP MARK.

  Read from SkyrimSE.exe 1.6.1170. The spell's effect is the game's
  GuideEffect, and its Start (34351):

  - takes the mark the person put on their own map (40534), or the first door
    on the way to it;
  - has 34355 pick the nearest target of the game's own quests out of the
    person's quest target map (+0x5a8), into a pick it set to nothing first;
  - draws the way (34360) to whichever of the two is nearer. With neither it
    says so and ends the effect.

  Both read the person at this keyboard, never whoever cast the spell. So
  Clairvoyance led to a quest of the game's own where one was nearer than the
  mark, which nobody here follows. And a neighbour's cast, which every game
  near plays on its copy of them, drew the way to OUR mark for us, or told us
  that we have none.

  So the call of 34355 goes, which leaves the pick at the nothing it was set
  to, and Start runs for the person at this keyboard alone.

  This header holds what the install and its test both use; no game types.
*/
namespace GuideMarkPatch {
constexpr std::uint32_t kStartId = 34351;     // GuideEffect::Start
constexpr std::uint32_t kPickQuestId = 34355; // the nearest quest target
constexpr std::size_t kStartSlot = 0x14;      // in the effect's vtable

// The pick, set to nothing: no target, no quest, as far as can be.
constexpr std::size_t kEmptyOffset = 0x5e;
constexpr std::array<std::uint8_t, 0x17> kEmpty{
  0x0f, 0x57, 0xc0,                         // xorps xmm0,xmm0
  0xf3, 0x0f, 0x7f, 0x44, 0x24, 0x30,       // movdqu [rsp+30],xmm0
  0xf3, 0x0f, 0x10, 0x05, 0x49, 0xb0, 0x1b, 0x01, // movss xmm0,[FLT_MAX]
  0xf3, 0x0f, 0x11, 0x44, 0x24, 0x40        // movss [rsp+40],xmm0
};
// The call: the quest target map, the pick, 34355.
constexpr std::size_t kCallOffset = 0x106;
constexpr std::array<std::uint8_t, 0x12> kCall{
  0x49, 0x8d, 0x8f, 0xa8, 0x05, 0x00, 0x00, // lea rcx,[r15+5a8]
  0x48, 0x8d, 0x54, 0x24, 0x30,             // lea rdx,[rsp+30]
  0xe8, 0x09, 0x03, 0x00, 0x00,             // call 34355
  0x90                                      // nop
};
constexpr std::size_t kSite = kCallOffset + 12;
// One instruction as long as the call, that does nothing.
constexpr std::array<std::uint8_t, 5> kNothing{ 0x0f, 0x1f, 0x44, 0x00, 0x00 };

// Whether start, the code of GuideEffect::Start running at address startAt,
// is the one read, with its call going to pickAt.
inline bool Matches(const std::uint8_t* start, std::uintptr_t startAt,
                    std::uintptr_t pickAt)
{
  if (std::memcmp(start + kEmptyOffset, kEmpty.data(), kEmpty.size()) != 0 ||
      std::memcmp(start + kCallOffset, kCall.data(), kCall.size()) != 0) {
    return false;
  }
  std::int32_t away = 0;
  std::memcpy(&away, start + kSite + 1, sizeof(away));
  return startAt + kSite + 5 + away == pickAt;
}
}
