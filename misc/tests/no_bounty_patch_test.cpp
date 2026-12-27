// Thornswood #10415: Skyrim gives nobody a bounty. See
// skyrim-platform/src/platform_lib/NoBountyPatch.h.
//
// This runs the game's own instructions from 37679, where a crime is charged
// (its bytes as the 1.6.1170 executable has them), and the start of
// SetCrimeGold (40638), on a private page, before and after the patch, so
// what is checked is the very instruction stream the game would run. The
// calls in the window go to stand-ins here. No game, DLL, user data or game
// assets are involved.
#include "NoBountyPatch.h"
#include <cstddef>
#include <cstdio>
#include <stdexcept>
#include <vector>
#ifdef _WIN32
#  define WIN32_LEAN_AND_MEAN
#  define NOMINMAX
#  include <Windows.h>
#  define MS_ABI
#else
#  include <sys/mman.h>
#  define MS_ABI __attribute__((ms_abi))
#endif

namespace P = NoBountyPatch;
using Bytes = std::vector<std::uint8_t>;
int failed = 0;
#define CHECK(x)                                                              \
  do {                                                                        \
    if (!(x)) {                                                               \
      ++failed;                                                               \
      std::printf("FAIL line %d: %s\n", __LINE__, #x);                        \
    } else {                                                                  \
      std::printf("PASS %s\n", #x);                                           \
    }                                                                         \
  } while (0)

class Code
{
public:
  Code()
  {
#ifdef _WIN32
    memory = static_cast<std::uint8_t*>(
      VirtualAlloc(nullptr, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
#else
    auto* ptr = mmap(nullptr, 4096, PROT_READ | PROT_WRITE,
                     MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    memory = ptr == MAP_FAILED ? nullptr : static_cast<std::uint8_t*>(ptr);
#endif
    if (!memory)
      throw std::runtime_error("cannot allocate native fixture");
  }
  ~Code()
  {
#ifdef _WIN32
    VirtualFree(memory, 0, MEM_RELEASE);
#else
    munmap(memory, 4096);
#endif
  }
  std::uintptr_t At(std::size_t n)
  {
    return reinterpret_cast<std::uintptr_t>(memory + n);
  }
  template <class T>
  void Put(std::size_t at, const T& bytes)
  {
    if (at + bytes.size() > 4096)
      throw std::runtime_error("native fixture is too large");
    std::memcpy(memory + at, bytes.data(), bytes.size());
  }
  void Seal()
  {
#ifdef _WIN32
    DWORD previous;
    if (!VirtualProtect(memory, 4096, PAGE_EXECUTE_READ, &previous))
      throw std::runtime_error("cannot execute native fixture");
    FlushInstructionCache(GetCurrentProcess(), memory, 4096);
#else
    if (mprotect(memory, 4096, PROT_READ | PROT_EXEC))
      throw std::runtime_error("cannot execute native fixture");
#endif
  }
  std::uint8_t* memory;
};

void Address(Bytes& out, std::uintptr_t address)
{
  for (unsigned i = 0; i < 8; ++i)
    out.push_back(std::uint8_t(std::uint64_t(address) >> (i * 8)));
}

// Turns the rel32 at `at`, in code that runs from `base`, to `to`.
void Point(Bytes& code, std::size_t at, std::size_t base, std::size_t to)
{
  const auto relative =
    std::int32_t(std::int64_t(to) - std::int64_t(base + at + 4));
  std::memcpy(code.data() + at, &relative, sizeof(relative));
}

// What the window reads and writes of a crime.
struct Crime
{
  std::uint32_t pad;
  std::uint32_t kind;
  std::uint8_t unread[0x50];
  std::uint32_t gold;
  std::uint32_t pad2;
  void* faction;
};
static_assert(offsetof(Crime, gold) == 0x58);
static_assert(offsetof(Crime, faction) == 0x60);

struct Criminal
{
  void** vtable;
};

constexpr std::uint16_t kGold = 1000;
int amounts = 0;
int charges = 0;
Criminal* charged = nullptr;
void* chargedFaction = nullptr;
std::int32_t chargedGold = 0;
bool chargedViolent = false;

MS_ABI std::int32_t Taken(Crime*)
{
  return 0;
}
MS_ABI std::uint16_t Amount(void*, std::uint32_t, void*, std::int32_t)
{
  ++amounts;
  return kGold;
}
MS_ABI bool Violent(Crime*)
{
  return true;
}
MS_ABI std::int32_t ModCrimeGold(Criminal* who, void* faction, bool violent,
                                 std::int32_t gold)
{
  ++charges;
  charged = who;
  chargedFaction = faction;
  chargedViolent = violent;
  chargedGold = gold;
  return gold;
}

// 37679 from the check for the player on.
using Charge = void(MS_ABI*)(Criminal*, Crime*, void* reporter, void* faction);

void RunCharge(bool patched, Criminal* player, Criminal* criminal,
               Crime* crime, void* reporter, void* faction)
{
  constexpr std::size_t window = 0x100, thunks = 0x400, data = 0x80;
  amounts = charges = 0;
  charged = nullptr;
  chargedFaction = nullptr;
  chargedGold = 0;
  chargedViolent = false;

  Code code;
  // Saves what the window uses, sets it as 37679 has it, and goes in.
  Bytes entry{
    0x53, 0x56, 0x57,         // push rbx; push rsi; push rdi
    0x41, 0x54, 0x41, 0x55,   // push r12; push r13
    0x41, 0x56,               // push r14
    0x48, 0x83, 0xec, 0x28,   // sub rsp, 0x28
    0x48, 0x89, 0xcb,         // mov rbx, rcx
    0x49, 0x89, 0xd5,         // mov r13, rdx
    0x4d, 0x89, 0xc4,         // mov r12, r8
    0x4d, 0x89, 0xce,         // mov r14, r9
    0xe9, 0,    0,    0,    0 // jmp window
  };
  Point(entry, entry.size() - 4, 0, window);
  code.Put(0, entry);

  Bytes singleton;
  Address(singleton, reinterpret_cast<std::uintptr_t>(player));
  code.Put(data, singleton);

  Bytes game(P::kCharge.begin(), P::kCharge.end());
  Point(game, 3, window, data); // cmp rbx, [the player]
  const auto call = [&](std::size_t at, auto* to) {
    if (game[at] != 0xe8)
      throw std::runtime_error("not a call");
    Bytes jump{ 0xff, 0x25, 0, 0, 0, 0 };
    Address(jump, reinterpret_cast<std::uintptr_t>(to));
    code.Put(thunks + at * 16, jump);
    Point(game, at + 1, window, thunks + at * 16);
  };
  call(0x18, &Taken);
  call(0x28, &Amount);
  call(0x33, &Violent);
  code.Put(window, game);

  // The message after the charge is left out: on to +0x281.
  Bytes on{ 0xe9, 0, 0, 0, 0 };
  Point(on, 1, window + P::kCharge.size(), window + P::kAfterCharge);
  code.Put(window + P::kCharge.size(), on);
  code.Put(window + P::kAfterCharge, P::kAfterChargeBytes);
  code.Put(window + P::kAfterCharge + P::kAfterChargeBytes.size(),
           Bytes{ 0x48, 0x83, 0xc4, 0x28, 0x41, 0x5e, 0x41, 0x5d, 0x41, 0x5c,
                  0x5f, 0x5e, 0x5b, 0xc3 });
  if (patched)
    code.Put(window + P::kNotThePlayer, P::kAlways);
  code.Seal();
  reinterpret_cast<Charge>(code.At(0))(criminal, crime, reporter, faction);
}

// SetCrimeGold: the game's start, then a body that notes the amount it was
// asked to store.
std::int32_t stored = 0;
using Store = void(MS_ABI*)(void* player, void* faction, bool, std::int32_t);

void RunStore(bool patched, void* player, void* faction, std::int32_t gold)
{
  constexpr std::size_t function = 0x100;
  Code code;
  stored = 0;
  Bytes body(P::kStore.begin(), P::kStore.end());
  body.insert(body.end(), { 0x48, 0xb8 }); // mov rax, &stored
  Address(body, reinterpret_cast<std::uintptr_t>(&stored));
  body.insert(body.end(),
              { 0x44, 0x89, 0x08,                   // mov [rax], r9d
                0x48, 0x83, 0xc4, 0x40,             // add rsp, 0x40
                0x41, 0x5e, 0x41, 0x5d,             // pop r14; pop r13
                0x5e, 0x5b, 0x5d });                // pop rsi; rbx; rbp
  Point(body, 5, function, function + body.size()); // je to its ret
  body.push_back(0xc3);
  code.Put(function, body);
  if (patched)
    code.Put(function, P::kReturn);
  code.Seal();
  reinterpret_cast<Store>(code.At(function))(player, faction, true, gold);
}

int main()
{
  // Only the game's own bytes are patched.
  {
    std::vector<std::uint8_t> charge(P::kAfterCharge + 4, 0xcc);
    std::memcpy(charge.data(), P::kCharge.data(), P::kCharge.size());
    std::memcpy(charge.data() + P::kAfterCharge, P::kAfterChargeBytes.data(),
                4);
    CHECK(P::ChargeMatches(charge.data()));
    charge[P::kNotThePlayer] ^= 1;
    CHECK(!P::ChargeMatches(charge.data()));
    charge[P::kNotThePlayer] ^= 1;
    charge[P::kAfterCharge] ^= 1;
    CHECK(!P::ChargeMatches(charge.data()));
    auto store = P::kStore;
    CHECK(P::StoreMatches(store.data()));
    store[0] ^= 1;
    CHECK(!P::StoreMatches(store.data()));
  }
  // The jump that is made always lands where the game's own does.
  {
    std::int32_t distance;
    std::memcpy(&distance, P::kCharge.data() + P::kNotThePlayer + 2, 4);
    CHECK(P::kCharge[P::kNotThePlayer] == 0x0f &&
          P::kCharge[P::kNotThePlayer + 1] == 0x85);
    CHECK(P::kNotThePlayer + 6 + std::size_t(distance) == P::kAfterCharge);
  }

  void* vtable[0x5b0 / 8 + 1]{};
  vtable[0x5b0 / 8] = reinterpret_cast<void*>(&ModCrimeGold);
  Criminal player{ vtable }, npc{ vtable };
  int reporter = 0, faction = 0;
  for (const bool patched : { false, true }) {
    for (auto* criminal : { &player, &npc }) {
      Crime crime{};
      crime.kind = 2; // trespass
      RunCharge(patched, &player, criminal, &crime, &reporter, &faction);
      const bool pays = !patched && criminal == &player;
      std::printf("     patched %d, the %s: charged %d\n", patched,
                  criminal == &player ? "player" : "NPC", chargedGold);
      CHECK(charges == (pays ? 1 : 0));
      CHECK(amounts == (pays ? 1 : 0));
      CHECK(crime.gold == (pays ? kGold : 0u));
      if (pays) {
        CHECK(charged == &player && chargedFaction == &faction &&
              chargedGold == kGold && chargedViolent);
      }
      // What the callers go on with is there either way.
      CHECK(crime.faction == &faction);
    }
  }

  for (const bool patched : { false, true }) {
    RunStore(patched, &player, &faction, 40);
    std::printf("     patched %d: stored %d\n", patched, stored);
    CHECK(stored == (patched ? 0 : 40));
    RunStore(patched, &player, nullptr, 40);
    CHECK(stored == 0);
  }

  std::printf("%s\n", failed ? "FAIL" : "PASS all");
  return failed ? 1 : 0;
}
