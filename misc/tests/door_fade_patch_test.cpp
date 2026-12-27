// Thornswood #8996: a door the server answers starts no fade of its own. See
// skyrim-platform/src/platform_lib/DoorFadePatch.h.
//
// This runs the game's own instructions from 17933, where the player walks
// into an automatic door (its bytes as the 1.6.1170 executable has them), on
// a private page, before and after the patch, for blocked doors and others,
// so what is checked is the very instruction stream the game would run, not
// its spelling. The three calls in the window go to stand-ins here: what
// they were asked for is what the game would have been asked for. No game,
// DLL, user data or game assets are involved.
#include "DoorFadePatch.h"
#include <cstdio>
#include <stdexcept>
#ifdef _WIN32
#  define WIN32_LEAN_AND_MEAN
#  define NOMINMAX
#  include <Windows.h>
#  define MS_ABI
#else
#  include <sys/mman.h>
#  define MS_ABI __attribute__((ms_abi))
#endif

namespace P = DoorFadePatch;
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
  void Put(std::size_t at, const P::Bytes& bytes)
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

// The door reference, as the helper below reads it.
struct Door
{
  bool blocked = false;
};

int asked = 0;   // the helper's calls
int pressed = 0; // presses made in place of the fade's
int handles = 0; // 19846: the game makes the door's handle
int fades = 0;   // 52848: the game starts the fade
int went = 0;    // 20216: the game goes on past the fade
Door* handled = nullptr;
Door* goneOn = nullptr;
std::uint32_t fadedHandle = 0;
bool misaligned = false;

void Reset()
{
  asked = pressed = handles = fades = went = 0;
  handled = goneOn = nullptr;
  fadedHandle = 0;
}

// Notes a call made with RSP off the 16-byte alignment the ABI promises.
#define CHECK_ALIGNED()                                                       \
  do {                                                                        \
    alignas(16) volatile std::uint8_t probe[16];                              \
    if (reinterpret_cast<std::uintptr_t>(probe) % 16)                         \
      misaligned = true;                                                      \
  } while (0)

// Stands for DoorFade.cpp's PressedForServer: a blocked door is pressed.
MS_ABI bool PressedForServer(Door* door)
{
  ++asked;
  CHECK_ALIGNED();
  if (!door || !door->blocked)
    return false;
  ++pressed;
  return true;
}

constexpr std::uint32_t kHandle = 0x8996;
MS_ABI std::uint32_t* MakeHandle(Door* door, std::uint32_t* out)
{
  ++handles;
  handled = door;
  *out = kHandle;
  return out;
}

// The game's AutoDoorFadeCallback, as far as the window fills it in.
struct Callback
{
  void* vtable;
  std::uint32_t references;
  std::uint32_t pad;
  std::uint32_t handle;
};
alignas(16) std::uint8_t callbackMemory[0x20];
MS_ABI void* Allocate(std::size_t size)
{
  return size <= sizeof(callbackMemory) ? callbackMemory : nullptr;
}
MS_ABI void Nothing()
{
}
MS_ABI void StartFade(float, Callback* callback)
{
  ++fades;
  fadedHandle = callback->handle;
}
MS_ABI void* GoOn(Door* door)
{
  ++went;
  goneOn = door;
  return nullptr;
}

// 17933 from the fade on: RBX the door, EBP 1 (the inner circle), its frame
// as the game's, so [rsp+0x68] is the caller's own space as it is there.
using Crossing = void(MS_ABI*)(Door* door);

class Fixture
{
public:
  explicit Fixture(bool patched)
  {
    constexpr std::size_t window = 0x100, stub = 0x300, thunks = 0x400;
    // push rdi; sub rsp,0x40; mov [rsp+0x50],rbx; mov [rsp+0x58],rbp;
    // mov rbx,rcx; mov ebp,1; jmp window
    P::Bytes entry{ 0x57, 0x48, 0x83, 0xec, 0x40, 0x48, 0x89, 0x5c,
                    0x24, 0x50, 0x48, 0x89, 0x6c, 0x24, 0x58, 0x48,
                    0x89, 0xcb, 0xbd, 1,    0,    0,    0,    0xe9 };
    Relative(entry, 0, window);
    code.Put(0, entry);

    // The game's window. Only what points out of it is turned to this page.
    P::Bytes game(P::kWindow.begin(), P::kWindow.end());
    const auto call = [&](std::size_t at, auto* to) {
      const auto thunk = thunks + at * 16;
      P::Bytes jump{ 0xff, 0x25, 0, 0, 0, 0 };
      P::Address(jump, reinterpret_cast<std::uintptr_t>(to));
      code.Put(thunk, jump);
      Point(game, at + 1, window + at + 5, thunk);
    };
    call(P::kHandleCall, &MakeHandle);
    call(0x14, &Nothing); // 82088
    call(0x1B, &Nothing); // 52316
    call(0x23, &Allocate);
    call(P::kFadeCall, &StartFade);
    call(0x64, &GoOn);
    constexpr std::size_t data = 0x80;
    Point(game, 0x10, window + 0x14, data); // mov rcx, [UI]
    Point(game, 0x3F, window + 0x43, data); // lea rax, [vtable]
    Point(game, 0x58, window + 0x5C, data); // movss xmm0, [seconds]
    code.Put(window, game);
    // mov rbx,[rsp+0x50]; mov rbp,[rsp+0x58]; add rsp,0x40; pop rdi; ret
    code.Put(window + game.size(),
             P::Bytes{ 0x48, 0x8b, 0x5c, 0x24, 0x50, 0x48, 0x8b, 0x6c, 0x24,
                       0x58, 0x48, 0x83, 0xc4, 0x40, 0x5f, 0xc3 });
    if (patched) {
      code.Put(stub,
               P::Stub(reinterpret_cast<std::uintptr_t>(&PressedForServer),
                       code.At(window + P::kFade),
                       code.At(window + P::kNoFade)));
      code.Put(window + P::kSite,
               P::Replacement(code.At(window), code.At(stub)));
    }
    code.Seal();
  }
  void WalkInto(Door& door)
  {
    Reset();
    reinterpret_cast<Crossing>(code.memory)(&door);
  }

private:
  static void Point(P::Bytes& bytes, std::size_t at, std::size_t next,
                    std::size_t to)
  {
    const auto relative =
      std::uint32_t(std::int32_t(std::int64_t(to) - std::int64_t(next)));
    for (unsigned i = 0; i < 4; ++i)
      bytes[at + i] = std::uint8_t(relative >> (8 * i));
  }
  static void Relative(P::Bytes& bytes, std::size_t at, std::size_t to)
  {
    const auto from = bytes.size();
    bytes.resize(from + 4);
    Point(bytes, from, at + from + 4, to);
  }
  Code code;
};

int main()
{
  CHECK(P::Matches(P::kWindow.data()));
  CHECK(P::CallbackMatches(P::kCallbackWrite.data()));
  {
    auto changed = P::kWindow;
    changed[0x67] ^= 1;
    CHECK(!P::Matches(changed.data()));
  }
  // The two calls, read at the game's own addresses: the window at
  // 0x27F007, 19846 at 0x2EFAC0 and 52848 at 0x9769B0.
  {
    std::uint8_t game[P::kWindow.size()];
    std::memcpy(game, P::kWindow.data(), P::kWindow.size());
    const auto window = reinterpret_cast<std::uintptr_t>(game);
    const auto base = window - 0x27F007;
    CHECK(P::CallTarget(window, P::kHandleCall) - base == 0x2EFAC0);
    CHECK(P::CallTarget(window, P::kFadeCall) - base == 0x9769B0);
    CHECK(P::CallTarget(window, P::kSite) == 0);
  }
  CHECK(P::kFadeCall + 5 == P::kNoFade);
  CHECK(P::Replacement(0x1000, 0x2000).size() == P::kSiteSize);

  Fixture game(false), patched(true);
  for (bool blocked : { false, true }) {
    Door door;
    door.blocked = blocked;
    // The game fades for every door somebody walks into, blocked or not.
    // This is the fault: nothing but a load ends that fade.
    game.WalkInto(door);
    CHECK(fades == 1);
    CHECK(fadedHandle == kHandle);
    CHECK(went == 1);
    CHECK(asked == 0);

    // Patched: a blocked door is pressed once and no fade starts. Any other
    // door fades as before, for the same handle.
    patched.WalkInto(door);
    CHECK(asked == 1);
    CHECK(pressed == (blocked ? 1 : 0));
    CHECK(fades == (blocked ? 0 : 1));
    CHECK(handles == (blocked ? 0 : 1));
    if (!blocked) {
      CHECK(handled == &door);
      CHECK(fadedHandle == kHandle);
    }
    CHECK(went == 1);
    CHECK(goneOn == &door);
  }
  CHECK(!misaligned);
  std::printf(failed ? "FAILED %d\n" : "all passed\n", failed);
  return failed ? 1 : 0;
}
