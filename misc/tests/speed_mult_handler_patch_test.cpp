// Thornswood #4663: a SpeedMult change moves the actor at once. See
// skyrim-platform/src/platform_lib/SpeedMultHandlerPatch.h.
//
// This checks the install against the 1.6.1170 executable's own bytes (where
// the dispatcher's table and the handler's calls land, as rvas) and then runs
// the game's own handler bytes (38491) the way the dispatcher calls a handler
// from the table, with only its call, its state load and its tail jump
// pointed at stand-ins on the same private page. No game, DLL, user data or
// game assets are involved.
#include "SpeedMultHandlerPatch.h"
#include <cstdio>
#include <stdexcept>
#include <vector>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#define MS_ABI
#else
#include <sys/mman.h>
#define MS_ABI __attribute__((ms_abi))
#endif

namespace P = SpeedMultHandlerPatch;
using Bytes = std::vector<std::uint8_t>;
int failed = 0;
#define CHECK(x) do { if (!(x)) { ++failed; std::printf("FAIL line %d: %s\n", __LINE__, #x); } else { std::printf("PASS %s\n", #x); } } while (0)

// Where these sit in SkyrimSE.exe 1.6.1170 (Address Library ids 38470,
// 38491, 38490; 37941; the table; 67fac0), read on 7 Dec 2026.
constexpr std::uintptr_t kDispatcherRva = 0x6b2a40;
constexpr std::uintptr_t kHandlerRva = 0x6b3de0;
constexpr std::uintptr_t kCarryWeightHandlerRva = 0x6b3d40;
constexpr std::uintptr_t kRefreshRva = 0x69b6b0;
constexpr std::uintptr_t kTableRva = 0x319a460;
constexpr std::uintptr_t kClearRva = 0x67fac0;

// CarryWeight's handler (38490) up to and through its first call, as read.
const Bytes kCarryWeightHandlerStart{
  0x40, 0x53, 0x48, 0x83, 0xec, 0x40, 0x0f, 0x29, 0x74, 0x24, 0x30, 0x48,
  0x8b, 0xd9, 0x0f, 0x29, 0x7c, 0x24, 0x20, 0x0f, 0x28, 0xf2, 0x0f, 0x28,
  0xfb, 0xe8, 0x62, 0xbd, 0xfc, 0xff
};

// The rva a relative reference in a copy of the bytes lands on, when the
// copy stands for the bytes at rva `at`.
template <class F>
std::uintptr_t LandsOn(const std::uint8_t* copy, std::uintptr_t at, F f)
{
  const auto copyAt = reinterpret_cast<std::uintptr_t>(copy);
  return at + (f(copyAt) - copyAt);
}

class Code
{
public:
  Code()
  {
#ifdef _WIN32
    memory = static_cast<std::uint8_t*>(VirtualAlloc(nullptr, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
#else
    auto* ptr = mmap(nullptr, 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    memory = ptr == MAP_FAILED ? nullptr : static_cast<std::uint8_t*>(ptr);
#endif
    if (!memory) throw std::runtime_error("cannot allocate native fixture");
  }
  ~Code()
  {
#ifdef _WIN32
    VirtualFree(memory, 0, MEM_RELEASE);
#else
    munmap(memory, 4096);
#endif
  }
  std::uintptr_t At(std::size_t n) { return reinterpret_cast<std::uintptr_t>(memory + n); }
  void Put(std::size_t at, const Bytes& bytes)
  {
    if (at + bytes.size() > 4096) throw std::runtime_error("native fixture is too large");
    std::memcpy(memory + at, bytes.data(), bytes.size());
  }
  void PutRelative(std::size_t at, std::uintptr_t target, std::size_t next)
  {
    const auto relative = std::int32_t(std::int64_t(target) - std::int64_t(At(next)));
    std::memcpy(memory + at, &relative, sizeof(relative));
  }
  void Seal()
  {
#ifdef _WIN32
    DWORD previous;
    if (!VirtualProtect(memory, 4096, PAGE_EXECUTE_READ, &previous))
      throw std::runtime_error("cannot execute native fixture");
    FlushInstructionCache(GetCurrentProcess(), memory, 4096);
#else
    if (mprotect(memory, 4096, PROT_READ | PROT_EXEC)) throw std::runtime_error("cannot execute native fixture");
#endif
  }
private:
  std::uint8_t* memory;
};

void Address(Bytes& out, std::uint64_t address)
{
  for (unsigned i = 0; i < 8; ++i) out.push_back(std::uint8_t(address >> (i * 8)));
}
Bytes Jump(std::uint64_t target)
{
  Bytes out{ 0xff, 0x25, 0, 0, 0, 0 };
  Address(out, target);
  return out;
}

// What the handler calls: 67fac0 (clears the process's cached pace bits) and
// 37941 (works the speeds out and hands them over), both with the actor.
int clears = 0, refreshes = 0;
void* clearedFor = nullptr;
void* refreshedFor = nullptr;
void MS_ABI FakeClear(void* actor) { ++clears; clearedFor = actor; }
void MS_ABI FakeRefresh(void* actor) { ++refreshes; refreshedFor = actor; }

// The game state the handler reads: bit 1 of +0x340 is set while loading.
struct alignas(16) State { std::uint8_t bytes[0x348]{}; };
void SetLoading(State& s, bool loading)
{
  const std::uint32_t v = loading ? 2u : 0u;
  std::memcpy(s.bytes + 0x340, &v, sizeof(v));
}

using Handler = void(MS_ABI*)(void* actor, std::int32_t value, float old, float change, void* fifth);

int main()
{
  // The table and the handler's calls are where the reading found them.
  CHECK(LandsOn(P::kDispatcherWindow.data(), kDispatcherRva + P::kDispatcherWindowOffset,
                [](std::uintptr_t w) { return P::Table(w); }) == kTableRva);
  CHECK(LandsOn(P::kHandler.data(), kHandlerRva,
                [](std::uintptr_t h) { return P::HandlerRefresh(h); }) == kRefreshRva);
  CHECK(LandsOn(P::kHandler.data(), kHandlerRva,
                [](std::uintptr_t h) { return P::HandlerClear(h); }) == kClearRva);
  CHECK(LandsOn(kCarryWeightHandlerStart.data(), kCarryWeightHandlerRva,
                [](std::uintptr_t h) { return P::CarryWeightHandlerClear(h); }) == kClearRva);
  CHECK(P::DispatcherMatches(P::kDispatcherWindow.data()));
  CHECK(P::HandlerMatches(P::kHandler.data()));
  {
    auto changed = P::kHandler;
    changed[P::kHandlerRefresh + 1] ^= 1;
    CHECK(!P::HandlerMatches(changed.data()));
  }
  CHECK(P::kSpeedMult < P::kSlots && P::kCarryWeight < P::kSlots);

  // The install: only into an empty SpeedMult slot of the table as read.
  constexpr std::uintptr_t inv = 0x1111, carry = 0x2222, handlerAt = 0x3333;
  {
    std::uintptr_t table[P::kSlots]{};
    table[P::kInventoryWeight] = inv;
    table[P::kCarryWeight] = carry;
    CHECK(P::Install(table, inv, carry, handlerAt) == P::Result::Written);
    CHECK(table[P::kSpeedMult] == handlerAt);
    CHECK(table[P::kInventoryWeight] == inv && table[P::kCarryWeight] == carry);
    CHECK(P::Install(table, inv, carry, handlerAt) == P::Result::SpeedMultTaken);
  }
  {
    std::uintptr_t table[P::kSlots]{};
    table[P::kInventoryWeight] = inv;
    table[P::kCarryWeight] = 0x9999;
    CHECK(P::Install(table, inv, carry, handlerAt) == P::Result::WeightHandlersDiffer);
    CHECK(table[P::kSpeedMult] == 0);
  }
  {
    std::uintptr_t table[P::kSlots]{};
    table[P::kInventoryWeight] = inv;
    table[P::kCarryWeight] = carry;
    table[P::kSpeedMult] = 0x4444;
    CHECK(P::Install(table, inv, carry, handlerAt) == P::Result::SpeedMultTaken);
    CHECK(table[P::kSpeedMult] == 0x4444);
  }

  // The game's own handler, run as the dispatcher runs table[SpeedMult].
  Code code;
  State state;
  State* statePointer = &state;
  constexpr std::size_t handler = 0x00, clearStub = 0x100, refreshStub = 0x140, cells = 0x200;
  code.Put(handler, Bytes(P::kHandler.begin(), P::kHandler.end()));
  code.Put(clearStub, Jump(reinterpret_cast<std::uintptr_t>(&FakeClear)));
  code.Put(refreshStub, Jump(reinterpret_cast<std::uintptr_t>(&FakeRefresh)));
  Bytes cell;
  Address(cell, reinterpret_cast<std::uintptr_t>(statePointer));
  code.Put(cells, cell);
  code.PutRelative(handler + P::kHandlerClear + 1, code.At(clearStub), handler + P::kHandlerClear + 5);
  code.PutRelative(handler + P::kHandlerState + 3, code.At(cells), handler + P::kHandlerState + 7);
  code.PutRelative(handler + P::kHandlerRefresh + 1, code.At(refreshStub), handler + P::kHandlerRefresh + 5);
  code.Seal();

  std::uintptr_t table[P::kSlots]{};
  table[P::kInventoryWeight] = inv;
  table[P::kCarryWeight] = carry;
  CHECK(P::Install(table, inv, carry, code.At(handler)) == P::Result::Written);

  alignas(16) std::uint8_t actor[0x300]{};
  const auto dispatch = [&](std::size_t value) {
    if (table[value]) {
      reinterpret_cast<Handler>(table[value])(actor, std::int32_t(value), 100.f, -15.f, nullptr);
    }
  };

  SetLoading(state, false);
  dispatch(P::kSpeedMult);
  CHECK(clears == 1 && clearedFor == actor);
  CHECK(refreshes == 1 && refreshedFor == actor);

  // While the game loads, the cached pace is cleared and nothing is handed
  // over, as for the weight handlers.
  SetLoading(state, true);
  dispatch(P::kSpeedMult);
  CHECK(clears == 2);
  CHECK(refreshes == 1);

  if (failed) {
    std::printf("%d failed\n", failed);
    return 1;
  }
  std::printf("speed mult handler patch: all passed\n");
  return 0;
}
