// Thornswood #10549: Clairvoyance points at the person's own map mark. See
// skyrim-platform/src/platform_lib/GuideMarkPatch.h.
//
// The bytes below are GuideEffect::Start's two parts as SkyrimSE.exe 1.6.1170
// has them, at the places it has them (Address Library ids 34351 and 34355).
// The call's part is then run, as read and as written, with a stand-in where
// the quest target pick was. No game, DLL or game assets are involved.
#include "GuideMarkPatch.h"
#include <cstdio>
#include <cstdlib>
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

namespace P = GuideMarkPatch;
int failed = 0;
#define CHECK(x) do { if (!(x)) { ++failed; std::printf("FAIL line %d: %s\n", __LINE__, #x); } else { std::printf("PASS %s\n", #x); } } while (0)

constexpr std::uintptr_t kStartRva = 0x5b9340;
constexpr std::uintptr_t kPickRva = 0x5b9760;

std::uint8_t* CodePage()
{
#ifdef _WIN32
  return static_cast<std::uint8_t*>(VirtualAlloc(
    nullptr, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
#else
  void* page = mmap(nullptr, 4096, PROT_READ | PROT_WRITE | PROT_EXEC,
                    MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
  return page == MAP_FAILED ? nullptr : static_cast<std::uint8_t*>(page);
#endif
}

int main()
{
  std::vector<std::uint8_t> start(P::kCallOffset + P::kCall.size(), 0xcc);
  std::memcpy(&start[P::kEmptyOffset], P::kEmpty.data(), P::kEmpty.size());
  std::memcpy(&start[P::kCallOffset], P::kCall.data(), P::kCall.size());
  CHECK(P::Matches(start.data(), kStartRva, kPickRva));
  CHECK(!P::Matches(start.data(), kStartRva, kPickRva + 0x10));
  for (const auto at : { P::kEmptyOffset, P::kCallOffset }) {
    auto other = start;
    ++other[at];
    CHECK(!P::Matches(other.data(), kStartRva, kPickRva));
  }

  // The part with the call as a function: keep r15, make room for the pick at
  // [rsp+30], set it to nothing, run the part, and answer the picked target.
  auto* page = CodePage();
  if (!page) {
    std::printf("FAIL no page to run the bytes on\n");
    return 1;
  }
  const std::vector<std::uint8_t> before{
    0x41, 0x57,                                     // push r15
    0x48, 0x83, 0xec, 0x50,                         // sub rsp,50
    0x0f, 0x57, 0xc0,                               // xorps xmm0,xmm0
    0xf3, 0x0f, 0x7f, 0x44, 0x24, 0x30              // movdqu [rsp+30],xmm0
  };
  const std::vector<std::uint8_t> after{
    0x48, 0x8b, 0x44, 0x24, 0x30, // mov rax,[rsp+30]
    0x48, 0x83, 0xc4, 0x50,       // add rsp,50
    0x41, 0x5f,                   // pop r15
    0xc3                          // ret
  };
  // The stand-in for 34355 picks a target: mov qword ptr [rdx],7; ret
  const std::vector<std::uint8_t> pick{ 0x48, 0xc7, 0x02, 0x07,
                                        0x00, 0x00, 0x00, 0xc3 };
  auto* at = page;
  const auto put = [&](const std::uint8_t* bytes, std::size_t size) {
    std::memcpy(at, bytes, size);
    at += size;
  };
  put(before.data(), before.size());
  auto* call = at + (P::kSite - P::kCallOffset);
  put(P::kCall.data(), P::kCall.size());
  put(after.data(), after.size());
  const auto away = static_cast<std::int32_t>(at - (call + 5));
  put(pick.data(), pick.size());
  std::memcpy(call + 1, &away, sizeof(away));
  const auto run = reinterpret_cast<std::uint64_t(MS_ABI*)()>(page);
  CHECK(run() == 7);
  std::memcpy(call, P::kNothing.data(), P::kNothing.size());
  CHECK(run() == 0);

  return failed ? 1 : 0;
}
