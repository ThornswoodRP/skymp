#pragma once
#include <array>
#include <cstdint>
#include <cstring>

/*
  THORNSWOOD (Thornswood #4663). A SPEEDMULT CHANGE MOVES THE ACTOR AT ONCE.

  Thornswood slows a person in a storm, in the cold or when hurt by lowering
  SpeedMult (the front plugin's actor value tree). The game took the new
  value only once something else made it work the actor's speeds out again:
  a change of pace (sprint, sneak, a drawn weapon) or a change of carry or
  pack weight. Until then the person kept the old pace.

  Read from SkyrimSE.exe 1.6.1170 (Thornswood Ops issues/4663.md has the
  bytes and how they were read, issues/4663/read-speed*.js the readers):

  - 37944 works an actor's speeds out from its movement type, its size,
    SpeedMult / 100 and its armour weight. Nothing there is kept.
  - The speeds the actor moves at are kept on its AI process. 37941 works
    them out with 37944 and hands them over (6ef990), with nothing compared.
    38019 does the same only when the movement type's name changed, which
    is why a change of pace picks a new SpeedMult up.
  - Every change of an actor value goes through the dispatcher 38470, which
    calls table[value](actor, value, old value, change) from a table of 164
    handlers, one per actor value (the dispatcher's own lea names it).
  - At start the game fills that table (6054, in the C++ start-up list):
    InventoryWeight (0x1F) gets 38489 and CarryWeight (0x20) gets 38490.
    Both clear the process's cached pace bits (67fac0) and call 37941.
    SpeedMult (0x1E) gets no handler at all: that is the cause.
  - 38491 is the same handler without the weight checks: 67fac0, then 37941
    unless the game is in its loading state. Nothing in the executable puts
    it anywhere.

  So the fix gives SpeedMult the game's own handler: 38491 goes in table slot
  0x1E, once, at plugin load (after the C++ start-up list filled the table,
  before any actor exists). The window checks below make sure the table, the
  dispatcher and the handler are the ones this was read from; if anything
  differs nothing is written. No code is changed: the dispatcher already
  calls whatever the slot holds.

  This header holds what the install and its test both use; no game types.
*/
namespace SpeedMultHandlerPatch {
constexpr std::uint32_t kDispatcherId = 38470;  // actor value changed
constexpr std::uint32_t kInventoryWeightHandlerId = 38489;
constexpr std::uint32_t kCarryWeightHandlerId = 38490;
constexpr std::uint32_t kHandlerId = 38491;   // the one SpeedMult gets
constexpr std::uint32_t kRefreshId = 37941;   // hands the speeds over

constexpr std::size_t kSlots = 164;           // one per actor value
constexpr std::size_t kSpeedMult = 0x1E;
constexpr std::size_t kInventoryWeight = 0x1F;
constexpr std::size_t kCarryWeight = 0x20;

// The dispatcher from its table load to the read of the handler.
constexpr std::size_t kDispatcherWindowOffset = 0x14;
constexpr std::array<std::uint8_t, 0x38> kDispatcherWindow{
  0x48, 0x8d, 0x35, 0x05, 0x7a, 0xae, 0x02,        // lea rsi,[table]
  0xf3, 0x0f, 0x10, 0x35, 0x6d, 0x38, 0x95, 0x01,  // movss xmm6,[...]
  0x48, 0x8b, 0xf9,                                // mov rdi,rcx (actor)
  0x0f, 0x29, 0x7c, 0x24, 0x50,                    // movaps [rsp+50],xmm7
  0x0f, 0x57, 0xff,                                // xorps xmm7,xmm7
  0x48, 0x63, 0xda,                                // movsxd rbx,edx (value)
  0x44, 0x0f, 0x29, 0x44, 0x24, 0x40,              // movaps [rsp+40],xmm8
  0x44, 0x8b, 0xc3,                                // mov r8d,ebx
  0x44, 0x0f, 0x29, 0x4c, 0x24, 0x30,              // movaps [rsp+30],xmm9
  0x44, 0x0f, 0x28, 0xc3,                          // movaps xmm8,xmm3 (change)
  0x44, 0x0f, 0x28, 0xca,                          // movaps xmm9,xmm2 (old)
  0x48, 0x8b, 0x34, 0xde                           // mov rsi,[rsi+rbx*8]
};
constexpr std::size_t kTableLoad = 0x00;  // lea rsi,[rip+disp32], 7 bytes

// 38491 whole: 67fac0(actor); unless the loading bit, jmp 37941(actor).
constexpr std::array<std::uint8_t, 0x35> kHandler{
  0x40, 0x53,                                // push rbx
  0x48, 0x83, 0xec, 0x20,                    // sub rsp,0x20
  0x48, 0x8b, 0xd9,                          // mov rbx,rcx
  0xe8, 0xd2, 0xbc, 0xfc, 0xff,              // call 67fac0
  0x48, 0x8b, 0x05, 0xb3, 0x6d, 0xac, 0x02,  // mov rax,[state]
  0x8b, 0x90, 0x40, 0x03, 0x00, 0x00,        // mov edx,[rax+0x340]
  0xd1, 0xea,                                // shr edx,1
  0xf6, 0xc2, 0x01,                          // test dl,1
  0x75, 0x0d,                                // jne +0x2F (return)
  0x48, 0x8b, 0xcb,                          // mov rcx,rbx
  0x48, 0x83, 0xc4, 0x20,                    // add rsp,0x20
  0x5b,                                      // pop rbx
  0xe9, 0xa1, 0x78, 0xfe, 0xff,              // jmp 37941
  0x48, 0x83, 0xc4, 0x20,                    // add rsp,0x20
  0x5b,                                      // pop rbx
  0xc3                                       // ret
};
constexpr std::size_t kHandlerClear = 0x09;    // e8 rel32 to 67fac0
constexpr std::size_t kHandlerState = 0x0E;    // mov rax,[rip+disp32], 7 bytes
constexpr std::size_t kHandlerRefresh = 0x2A;  // e9 rel32 to 37941

inline std::uintptr_t Relative(std::uintptr_t at, std::size_t displacement,
                               std::size_t size)
{
  std::int32_t relative;
  std::memcpy(&relative, reinterpret_cast<const void*>(at + displacement),
              sizeof(relative));
  return at + size + std::intptr_t(relative);
}

inline bool DispatcherMatches(const std::uint8_t* window)
{
  return std::memcmp(window, kDispatcherWindow.data(),
                     kDispatcherWindow.size()) == 0;
}

inline bool HandlerMatches(const std::uint8_t* handler)
{
  return std::memcmp(handler, kHandler.data(), kHandler.size()) == 0;
}

// The handler table, from the dispatcher's own lea.
inline std::uintptr_t Table(std::uintptr_t window)
{
  return Relative(window + kTableLoad, 3, 7);
}

// Where the handler's tail jump goes (must be 37941).
inline std::uintptr_t HandlerRefresh(std::uintptr_t handler)
{
  return Relative(handler + kHandlerRefresh, 1, 5);
}

// Where the handler's first call goes. It must be where CarryWeight's
// handler (38490) makes its first call, at +0x19: both clear the same cached
// pace bits on the process (67fac0) before the speeds are worked out.
constexpr std::size_t kCarryWeightHandlerClear = 0x19;
inline std::uintptr_t HandlerClear(std::uintptr_t handler)
{
  return Relative(handler + kHandlerClear, 1, 5);
}
inline std::uintptr_t CarryWeightHandlerClear(std::uintptr_t carryWeightHandler)
{
  return Relative(carryWeightHandler + kCarryWeightHandlerClear, 1, 5);
}

enum class Result
{
  Written,
  WeightHandlersDiffer,  // the table is not the one this was read from
  SpeedMultTaken,        // something already handles SpeedMult
};

// Puts the handler in SpeedMult's slot when the table is as read: the two
// weight slots hold the game's weight handlers and SpeedMult's is empty.
inline Result Install(std::uintptr_t* table, std::uintptr_t inventoryWeight,
                      std::uintptr_t carryWeight, std::uintptr_t handler)
{
  if (table[kInventoryWeight] != inventoryWeight ||
      table[kCarryWeight] != carryWeight) {
    return Result::WeightHandlersDiffer;
  }
  if (table[kSpeedMult] != 0) {
    return Result::SpeedMultTaken;
  }
  table[kSpeedMult] = handler;
  return Result::Written;
}
}
