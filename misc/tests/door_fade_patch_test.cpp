// Thornswood #8996: a door the server answers starts no fade of its own. See
// skyrim-platform/src/platform_lib/DoorFadePatch.h.
//
// This runs the game's own automatic door test from 17926 (its bytes as the
// 1.6.1170 executable has them) on a private page, before and after the
// patch, for automatic and ordinary doors, blocked and not, so what is
// checked is the very instruction stream the game would run, not its
// spelling. No game, DLL, user data or game assets are involved.
#include "DoorFadePatch.h"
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

namespace P = DoorFadePatch;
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

// The door's BGSOpenCloseForm: its flags byte at +0x28, bit 2 automatic.
struct alignas(16) Form { std::uint8_t bytes[0x30]{}; };
// The door reference, as the helper below reads it.
struct Door
{
  bool blocked = false;
};

int asked = 0;
bool misaligned = false;
// Stands for DoorFade.cpp's WaitsForServer: whether the door's activation is
// blocked. Counts its calls, and notes a call made with RSP off the 16-byte
// alignment the ABI promises at a call.
MS_ABI bool WaitsForServer(Door* door)
{
  ++asked;
  alignas(16) volatile std::uint8_t probe[16];
  if (reinterpret_cast<std::uintptr_t>(probe) % 16) misaligned = true;
  return door && door->blocked;
}

// The window as the door's open enters it, with RSI the form and RBX the
// reference, RSP aligned with its outgoing area free. Returns 1 where the
// game goes to +0xDE (no fade), 0 where it goes on to the fade checks.
using Window = int(MS_ABI*)(Form* form, Door* door);

class Fixture
{
public:
  explicit Fixture(bool patched)
  {
    constexpr std::size_t window = 0x40, out = 0x180, stub = 0x200;
    // push rbx; push rsi; push rdi; sub rsp,0x20; mov rsi,rcx; mov rbx,rdx; jmp window
    P::Bytes entry{ 0x53, 0x56, 0x57, 0x48, 0x83, 0xec, 0x20, 0x48, 0x89, 0xce,
                    0x48, 0x89, 0xd3, 0xe9 };
    const auto toWindow = std::int32_t(window - (entry.size() + 4));
    for (unsigned i = 0; i < 4; ++i) entry.push_back(std::uint8_t(std::uint32_t(toWindow) >> (8 * i)));
    code.Put(0, entry);
    // The game's own test and branch, exactly as at 17926+0x60.
    code.Put(window, P::Bytes(P::kWindow.begin(), P::kWindow.begin() + P::kSiteSize));
    // fadeCheck: xor eax,eax; jmp out
    code.Put(window + P::kFadeCheck, Jump(window + P::kFadeCheck, { 0x31, 0xc0 }, out));
    // noFade: mov eax,1; jmp out
    code.Put(window + P::kNoFade, Jump(window + P::kNoFade, { 0xb8, 1, 0, 0, 0 }, out));
    // out: add rsp,0x20; pop rdi; pop rsi; pop rbx; ret
    code.Put(out, P::Bytes{ 0x48, 0x83, 0xc4, 0x20, 0x5f, 0x5e, 0x5b, 0xc3 });
    if (patched) {
      code.Put(stub, P::Stub(reinterpret_cast<std::uintptr_t>(&WaitsForServer),
                             code.At(window + P::kFadeCheck), code.At(window + P::kNoFade)));
      code.Put(window + P::kSite, P::Replacement(code.At(window), code.At(stub)));
    }
    code.Seal();
  }
  bool NoFade(Form& form, Door& door)
  {
    return reinterpret_cast<Window>(code.memory)(&form, &door) == 1;
  }

private:
  static P::Bytes Jump(std::size_t at, P::Bytes body, std::size_t to)
  {
    body.push_back(0xe9);
    const auto relative = std::int32_t(to - (at + body.size() + 4));
    for (unsigned i = 0; i < 4; ++i) body.push_back(std::uint8_t(std::uint32_t(relative) >> (8 * i)));
    return body;
  }
  Code code;
};

int main()
{
  // The window is the game's: every branch lands where the listing says.
  CHECK(P::kSiteSize + P::kWindow[5] == P::kNoFade);   // jne +0xDE, automatic
  CHECK(0x1D + P::kWindow[0x1C] == P::kNoFade);        // jne +0xDE, fading already
  CHECK(P::kFadeCheck == P::kSite + P::kSiteSize);
  CHECK(P::kNoFadeStepCall + 5 == P::kWindow.size());
  CHECK(P::Matches(P::kWindow.data()));
  {
    auto changed = P::kWindow;
    changed[3] = 0x04;
    CHECK(!P::Matches(changed.data()));
  }
  // The two calls, read at the game's own addresses: the window at
  // 0x27E7A0, 39451 at 0x6EB440 and 17924 at 0x27E310.
  {
    std::uint8_t game[P::kWindow.size()];
    std::memcpy(game, P::kWindow.data(), P::kWindow.size());
    const auto window = reinterpret_cast<std::uintptr_t>(game);
    const auto base = window - 0x27E7A0;
    CHECK(P::CallTarget(window, P::kFadeStateCall) - base == 0x6EB440);
    CHECK(P::CallTarget(window, P::kNoFadeStepCall) - base == 0x27E310);
    CHECK(P::CallTarget(window, P::kSite) == 0);
  }
  {
    const auto replacement = P::Replacement(0x1000, 0x2000);
    CHECK(replacement.size() == P::kSiteSize);
    CHECK(replacement[0] == 0xe9);
  }

  Fixture game(false), patched(true);
  for (bool automatic : { false, true }) {
    for (bool blocked : { false, true }) {
      Form form;
      form.bytes[0x28] = automatic ? 0x02 : 0x00;
      Door door;
      door.blocked = blocked;
      // The game: only an automatic door skips the fade.
      asked = 0;
      CHECK(game.NoFade(form, door) == automatic);
      CHECK(asked == 0);
      // Patched: a blocked door skips it too. An automatic one is never
      // asked about, as before.
      asked = 0;
      CHECK(patched.NoFade(form, door) == (automatic || blocked));
      CHECK(asked == (automatic ? 0 : 1));
    }
  }
  {
    // The other bits of the flags byte change nothing, as in the game.
    Form form;
    form.bytes[0x28] = 0xfd;
    Door door;
    CHECK(!game.NoFade(form, door));
    CHECK(!patched.NoFade(form, door));
    door.blocked = true;
    CHECK(patched.NoFade(form, door));
  }
  CHECK(!misaligned);
  std::printf(failed ? "FAILED %d\n" : "all passed\n", failed);
  return failed ? 1 : 0;
}
