// Thornswood #8967: the snow and rain pass runs only when snow or rain can
// fall. See skyrim-platform/src/platform_lib/PrecipitationOcclusionPatch.h.
//
// The gate must be the very rule the precipitation follows, so this runs the
// game's own sky test from Precipitation::Update (26179+0x4B, its bytes as
// the 1.6.1170 executable has them) on a private page, for every sky mode
// near the game's and every value of the flags byte, and checks the patch's
// rule gives the same answer each time. No game, DLL, user data or game
// assets are involved.
#include "PrecipitationOcclusionPatch.h"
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

namespace P = PrecipitationOcclusionPatch;
using Bytes = std::vector<std::uint8_t>;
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
  void Put(std::size_t at, const Bytes& bytes)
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

// A sky as the game's test reads it: the mode at +0x1BC, the flags at +0x1DC.
struct alignas(16) Sky
{
  std::uint8_t bytes[0x200]{};
  void Set(std::uint32_t mode, std::uint8_t flags)
  {
    std::memcpy(bytes + P::kSkyMode, &mode, sizeof(mode));
    bytes[P::kSkyFlags] = flags;
  }
};

// The game's test with RAX the sky and its answer at [rsp+0x20], as in
// 26179. Returns that answer: 1 when the precipitation is set to nothing.
using SkyTest = int(MS_ABI*)(Sky* sky);

class Fixture
{
public:
  Fixture()
  {
    // mov rax,rcx; sub rsp,0x28; mov byte [rsp+0x20],0xAA
    Bytes body{ 0x48, 0x89, 0xc8, 0x48, 0x83, 0xec, 0x28, 0xc6, 0x44, 0x24, 0x20, 0xaa };
    // the game's own 28 bytes
    body.insert(body.end(), P::kSkyCheck.begin(), P::kSkyCheck.end());
    // movzx eax, byte [rsp+0x20]; add rsp,0x28; ret
    body.insert(body.end(), { 0x0f, 0xb6, 0x44, 0x24, 0x20, 0x48, 0x83, 0xc4, 0x28, 0xc3 });
    code.Put(0, body);
    code.Seal();
  }
  int NothingFalls(Sky& sky) { return reinterpret_cast<SkyTest>(code.memory)(&sky); }

private:
  Code code;
};

int main()
{
  // The game's test reads the fields this patch reads, the mode it compares
  // with is the full sky, and its branches stay inside the block: jne lands
  // on "mov byte [rsp+0x20], 1", jbe just past the block.
  {
    std::uint32_t modeField, flagsField;
    std::memcpy(&modeField, P::kSkyCheck.data() + 2, 4);
    std::memcpy(&flagsField, P::kSkyCheck.data() + 11, 4);
    CHECK(modeField == P::kSkyMode);
    CHECK(flagsField == P::kSkyFlags);
    CHECK(P::kSkyCheck[6] == P::kSkyModeFull);
    CHECK(P::kSkyCheck[15] == P::kSkyFlagNoPrecipitation);
    CHECK(9 + P::kSkyCheck[8] == 23);
    CHECK(P::kSkyCheck[23] == 0xc6 && P::kSkyCheck[27] == 0x01);
    CHECK(23 + P::kSkyCheck[22] == P::kSkyCheck.size());
  }

  // Every mode from 0 to 7 and every flags byte: the patch's rule is the
  // game's own, answer for answer.
  {
    Fixture game;
    Sky sky;
    int checked = 0, same = 0, falls = 0;
    for (std::uint32_t mode = 0; mode < 8; ++mode) {
      for (unsigned flags = 0; flags < 256; ++flags) {
        sky.Set(mode, std::uint8_t(flags));
        const bool gameFalls = game.NothingFalls(sky) == 0;
        const bool patchFalls = P::PrecipitationCanFall(sky.bytes);
        ++checked;
        same += gameFalls == patchFalls;
        falls += patchFalls;
      }
    }
    CHECK(checked == 8 * 256);
    CHECK(same == checked);
    // Only the full sky with bit 4 clear: half of the 256 flags bytes.
    CHECK(falls == 128);
  }

  // The interior (mode 1) never lets it fall, whatever the flags; the full
  // sky does unless bit 4 is set; no sky at all is no snow.
  CHECK(!P::PrecipitationCanFall(1, 0));
  CHECK(!P::PrecipitationCanFall(2, 0));
  CHECK(P::PrecipitationCanFall(3, 0));
  CHECK(P::PrecipitationCanFall(3, 0xfb));
  CHECK(!P::PrecipitationCanFall(3, 0x04));
  CHECK(!P::PrecipitationCanFall(nullptr));

  // The thunk Main::Draw calls, read at the game's own address: 107144 at
  // 0x14CE1C0 is one jmp to 26175 at 0x4076C0.
  {
    std::uint8_t game[P::kThunkSize]{ 0xe9, 0xfb, 0x94, 0xf3, 0xfe };
    const auto thunk = reinterpret_cast<std::uintptr_t>(game);
    const auto base = thunk - 0x14CE1C0;
    CHECK(P::JmpTarget(thunk) - base == 0x4076C0);
    game[0] = 0xe8;
    CHECK(P::JmpTarget(thunk) == 0);
  }

  std::printf(failed ? "FAILED %d\n" : "all passed\n", failed);
  return failed ? 1 : 0;
}
