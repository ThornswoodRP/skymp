#pragma once
#include <array>
#include <cstdint>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <vector>

/*
  THORNSWOOD (Thornswood #8722). THE SECOND PATH THAT FREES A FURNITURE
  LOAD'S LISTENER WITH THE LOAD STILL QUEUED.

  On 9 December 2026 a tester on Main crashed at SkyrimSE.exe+0BCCE24 (63997
  returning from its `call [rax+8]` at +0xC1): RIP 4, so the call went through
  a vtable the heap had already reused. RDX was 4, the request id only 39291
  makes, an actor's furniture interaction load whose listener is the
  InstantInteractionCallback the actor's process holds at +0x230. It is the
  crash of #6884, and that tester's next session logged the #6884 patch
  installed, so the patch was in the game and a second path frees the
  listener.

  That path is 40100, which empties every animation set slot of an actor's
  process. The game reaches it from TESObjectREFR::Disable, Actor::Predestroy,
  Actor::MoveToMiddleLow and Actor::MoveToLow (a cell change), Actor's load
  and the animation graph swap: the very things SkyMP does to actors around
  a cell change. Under the process lock it looks at each slot and puts the
  slot's queued request on a list to cancel only when the slot has no
  delivered set (count 0) or is slot 3. It cancels that list (63972), then
  forgets every slot's request, clears every delivered set, and drops the
  callback at +0x230, which frees it. So slot 4 holding a delivered set and a
  newer queued load (39291 asks again without clearing the slot) keeps that
  load registered with a freed listener, and the job thread calls into freed
  memory when the file arrives. Read from the game's own code in a crash
  snapshot of the 1.6.1170 executable; the reading is on Thornswood #8722.

  A non-zero slot 4 request with a delivered set is a live load: when a set is
  delivered, 39292 clears the slot's request. The cancel takes a request by its
  address under the manager's own lock and touches nothing when the request is
  not in its lists, the same cancel the game runs here for every other slot it
  collects, so the fix is the step the game leaves out: put slot 4's queued
  request on the cancel list too. Only slot 4's listener is freed here.

  This header holds what the native install and its test both use: the window
  of game bytes the patch is sure of, where its branches land, and the bytes
  that replace the slot test.
*/
namespace FurnitureLoadClearPatch {
using Bytes = std::vector<std::uint8_t>;

constexpr std::uint64_t kFunctionId = 40100;   // empties a process's slots
constexpr std::uint64_t kCancelListId = 63972; // cancels a list of requests

// 40100+0xBF to +0xD3 on 1.6.1170, with the slot array in R14, the slot's
// offset (index * 0x20) in RDI and its index in ESI:
//   cmp qword [r14+rdi], 0         the slot's queued request
//   je  skip                       none: nothing to cancel
//   cmp dword [r14+rdi+0x18], 0    <- Site: its delivered set's count
//   je  collect                    no set: cancel the request
//   cmp esi, 3
//   jne skip                       a set, and not slot 3: leave it queued
// collect:                         put the request on the cancel list
constexpr std::size_t kWindowOffset = 0xBF;
constexpr std::array<std::uint8_t, 0x14> kWindow{
  0x49, 0x83, 0x3c, 0x3e, 0x00,
  0x74, 0x53,
  0x41, 0x83, 0x7c, 0x3e, 0x18, 0x00,
  0x74, 0x05,
  0x83, 0xfe, 0x03,
  0x75, 0x46
};
// From the window's start.
constexpr std::size_t kSite = 7;          // the count test
constexpr std::size_t kSiteSize = 13;     // through the jne to skip
constexpr std::size_t kCollect = 0x14;    // the window's end
constexpr std::size_t kSkip = 0x5A;       // the loop's next slot
constexpr std::size_t kCancelListCall = 0x7A; // e8 rel32 to 63972
constexpr std::uint8_t kFurnitureSlot = 4;

inline bool Matches(const std::uint8_t* window)
{
  return std::memcmp(window, kWindow.data(), kWindow.size()) == 0;
}

// The list cancel 40100 calls once its loop is done, read from its call.
inline std::uintptr_t CancelListCall(std::uintptr_t window)
{
  const auto* call = reinterpret_cast<const std::uint8_t*>(window + kCancelListCall);
  if (call[0] != 0xe8) return 0;
  std::int32_t relative;
  std::memcpy(&relative, call + 1, sizeof(relative));
  return window + kCancelListCall + 5 + std::intptr_t(relative);
}

// The slot test with slot 4 added, the game's own instructions otherwise. No
// register is written, and neither branch target reads the flags.
inline Bytes Stub(std::uintptr_t skip, std::uintptr_t collect)
{
  Bytes out{
    0x41, 0x83, 0x7c, 0x3e, 0x18, 0x00, // cmp dword [r14+rdi+0x18], 0
    0x74, 0x18,                         // je collect
    0x83, 0xfe, 0x03,                   // cmp esi, 3
    0x74, 0x13,                         // je collect
    0x83, 0xfe, kFurnitureSlot,         // cmp esi, 4
    0x74, 0x0e,                         // je collect
    0xff, 0x25, 0, 0, 0, 0              // jmp [skip]
  };
  for (unsigned i = 0; i < 8; ++i) out.push_back(std::uint8_t(std::uint64_t(skip) >> (8 * i)));
  const Bytes jumpToCollect{ 0xff, 0x25, 0, 0, 0, 0 }; // jmp [collect]
  out.insert(out.end(), jumpToCollect.begin(), jumpToCollect.end());
  for (unsigned i = 0; i < 8; ++i) out.push_back(std::uint8_t(std::uint64_t(collect) >> (8 * i)));
  return out;
}

// The 13 bytes at the site: jmp stub, then nops nothing reaches.
inline Bytes Replacement(std::uintptr_t window, std::uintptr_t stub)
{
  const std::uintptr_t site = window + kSite;
  const auto distance = std::int64_t(stub) - std::int64_t(site + 5);
  if (distance < std::numeric_limits<std::int32_t>::min() ||
      distance > std::numeric_limits<std::int32_t>::max()) {
    throw std::runtime_error("furniture load clear stub is outside jump range");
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
