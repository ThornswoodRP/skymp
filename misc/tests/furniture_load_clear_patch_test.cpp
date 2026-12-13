// Thornswood #8722: clearing an actor's animation sets cancels its queued
// furniture load. See skyrim-platform/src/platform_lib/FurnitureLoadClearPatch.h.
//
// This runs the game's own window of 40100 (its bytes as the 1.6.1170
// executable has them) on a private page, before and after the patch, for
// every slot of a process's animation sets, so what is checked is the very
// instruction stream the game would run, not its spelling. No game, DLL, user
// data or game assets are involved.
#include "FurnitureLoadClearPatch.h"
#include <cstdio>
#include <stdexcept>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#define MS_ABI
#else
#include <sys/mman.h>
#define MS_ABI __attribute__((ms_abi))
#endif

namespace P = FurnitureLoadClearPatch;
int failed = 0;
#define CHECK(x) do { if (!(x)) { ++failed; std::printf("FAIL line %d: %s\n", __LINE__, #x); } else { std::printf("PASS %s\n", #x); } } while (0)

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
  void Put(std::size_t at, const P::Bytes& bytes)
  {
    if (at + bytes.size() > 4096) throw std::runtime_error("native fixture is too large");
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
    if (mprotect(memory, 4096, PROT_READ | PROT_EXEC)) throw std::runtime_error("cannot execute native fixture");
#endif
  }
  std::uint8_t* memory;
};

// A process's animation set slots, 0x20 bytes each: the queued request at
// +0x00, the delivered set's count at +0x18.
constexpr unsigned kSlots = 8;
struct alignas(16) Slots { std::uint8_t bytes[kSlots * 0x20]{}; };
void*& Request(Slots& s, unsigned i) { return *reinterpret_cast<void**>(s.bytes + i * 0x20); }
std::uint32_t& Count(Slots& s, unsigned i) { return *reinterpret_cast<std::uint32_t*>(s.bytes + i * 0x20 + 0x18); }

// The window as 40100's loop enters it, with R14, RDI and ESI set as the loop
// sets them. Returns 1 where the game would put the slot's request on the
// cancel list, 0 where it goes on to the next slot.
using Window = int(MS_ABI*)(std::uint8_t* slots, std::uint64_t offset, std::uint32_t index);

class Fixture
{
public:
  explicit Fixture(bool patched)
  {
    constexpr std::size_t window = 0x40, out = window + P::kSkip + 2, stub = 0x200;
    // push r14; push rdi; push rsi; mov r14, rcx; mov rdi, rdx; mov esi, r8d; jmp window
    P::Bytes entry{ 0x41, 0x56, 0x57, 0x56, 0x49, 0x89, 0xce, 0x48, 0x89, 0xd7, 0x44, 0x89, 0xc6, 0xe9 };
    const auto toWindow = std::int32_t(window - (entry.size() + 4));
    for (unsigned i = 0; i < 4; ++i) entry.push_back(std::uint8_t(std::uint32_t(toWindow) >> (8 * i)));
    code.Put(0, entry);
    code.Put(window, P::Bytes(P::kWindow.begin(), P::kWindow.end()));
    // collect: mov eax, 1; jmp out
    code.Put(window + P::kCollect,
             P::Bytes{ 0xb8, 1, 0, 0, 0, 0xeb, std::uint8_t(out - (window + P::kCollect + 7)) });
    // skip: xor eax, eax
    code.Put(window + P::kSkip, P::Bytes{ 0x31, 0xc0 });
    // out: pop rsi; pop rdi; pop r14; ret
    code.Put(out, P::Bytes{ 0x5e, 0x5f, 0x41, 0x5e, 0xc3 });
    if (patched) {
      code.Put(stub, P::Stub(code.At(window + P::kSkip), code.At(window + P::kCollect)));
      code.Put(window + P::kSite, P::Replacement(code.At(window), code.At(stub)));
    }
    code.Seal();
  }
  bool Collects(Slots& slots, unsigned i)
  {
    return reinterpret_cast<Window>(code.memory)(slots.bytes, std::uint64_t(i) << 5, i) == 1;
  }
private:
  Code code;
};

int main()
{
  // The window is the game's: every branch lands where the listing says.
  CHECK(7 + P::kWindow[6] == P::kSkip);                 // je skip, no request
  CHECK(15 + P::kWindow[14] == P::kCollect);            // je collect, no set
  CHECK(20 + P::kWindow[19] == P::kSkip);               // jne skip, not slot 3
  CHECK(P::kCollect == P::kWindow.size());
  CHECK(P::kSite + P::kSiteSize == P::kCollect);
  CHECK(P::Matches(P::kWindow.data()));
  {
    auto changed = P::kWindow;
    changed[17] = 0x04;
    CHECK(!P::Matches(changed.data()));
  }
  // 40100's list cancel, read at the game's own addresses: the window at
  // 0x720E9F, its call at 0x720F19 to 63972 at 0xBCAF20.
  {
    std::uint8_t game[0x80]{};
    std::memcpy(game, P::kWindow.data(), P::kWindow.size());
    const std::uint8_t call[] = { 0xe8, 0x02, 0xa0, 0x4a, 0x00 };
    std::memcpy(game + P::kCancelListCall, call, sizeof(call));
    const auto window = reinterpret_cast<std::uintptr_t>(game);
    CHECK(P::CancelListCall(window) - (window - 0x720E9F) == 0xBCAF20);
    game[P::kCancelListCall] = 0xe9;
    CHECK(P::CancelListCall(window) == 0);
  }
  {
    const auto replacement = P::Replacement(0x1000, 0x2000);
    CHECK(replacement.size() == P::kSiteSize);
    CHECK(replacement[0] == 0xe9);
  }

  Fixture game(false), patched(true);
  for (unsigned i = 0; i < kSlots; ++i) {
    for (std::uint32_t count : { 0u, 3u }) {
      Slots slots;
      Count(slots, i) = count;
      // No queued request: nothing is collected, patched or not.
      CHECK(!game.Collects(slots, i));
      CHECK(!patched.Collects(slots, i));
      int request = 0;
      Request(slots, i) = &request;
      // The game collects a queued request when no set is delivered, and
      // slot 3's always.
      const bool gameCollects = count == 0 || i == 3;
      CHECK(game.Collects(slots, i) == gameCollects);
      // Patched, slot 4's too: the crash's state is slot 4 with a set and a
      // queued load, which the game leaves registered as it frees the
      // listener.
      CHECK(patched.Collects(slots, i) == (gameCollects || i == P::kFurnitureSlot));
    }
  }
  {
    Slots slots;
    int request = 0;
    Request(slots, 4) = &request;
    Count(slots, 4) = 3;
    CHECK(!game.Collects(slots, 4));
    CHECK(patched.Collects(slots, 4));
  }
  std::printf(failed ? "FAILED %d\n" : "all passed\n", failed);
  return failed ? 1 : 0;
}
