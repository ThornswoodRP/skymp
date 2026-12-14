// Thornswood #8574: a person's character never starts Skyrim's own combat.
// See skyrim-platform/src/platform_lib/PersonCombatPatch.h.
//
// This runs the patched entry as machine code: a stand-in for 38561 that
// begins with the game's own 5 moved bytes and records what its body sees,
// the stub and the jump the install writes, called the way the game calls it.
// What is checked is the instruction stream the game would run, not its
// spelling. No game, DLL, user data or game assets are involved.
#include "PersonCombatPatch.h"
#include <array>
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

namespace P = PersonCombatPatch;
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
private:
  std::uint8_t* memory;
};

bool personsCopy = false;
int asks = 0;
void* askedOf = nullptr;
std::uint32_t alignAtAsk = 0xffffffff;

bool MS_ABI FakeIsPersonsCopy(void* actor)
{
  ++asks;
  askedOf = actor;
  return personsCopy;
}

// What the stand-in's body records: the four argument registers, whether R11
// held RSP as it was at entry, and that it ran.
struct Body { std::uint64_t rcx, rdx, r8, r9; std::int64_t r11Off; std::uint32_t entered, pad; };
Body body;

using Start = std::uint32_t(MS_ABI*)(void*, void*, void*, void*);

std::uint32_t RunEntry(bool patched, void* actor, void* target, void* group, void* fourth)
{
  Code code;
  body = Body{};
  body.r11Off = -1;
  asks = 0;
  askedOf = nullptr;
  alignAtAsk = 0xffffffff;

  constexpr std::size_t function = 0x100, stub = 0x200, checker = 0x300;

  // The stand-in for 38561: the game's own first 5 bytes, then a body that
  // records what it sees, undoes the two pushes and returns true.
  P::Bytes fn(P::kPrologue.begin(), P::kPrologue.begin() + P::kMoved);
  fn.insert(fn.end(), { 0x49, 0xba });  // mov r10,&body
  P::Address(fn, reinterpret_cast<std::uintptr_t>(&body));
  fn.insert(fn.end(), { 0x49, 0x89, 0x0a,                    // mov [r10],rcx
                        0x49, 0x89, 0x52, 0x08,              // mov [r10+8],rdx
                        0x4d, 0x89, 0x42, 0x10,              // mov [r10+16],r8
                        0x4d, 0x89, 0x4a, 0x18,              // mov [r10+24],r9
                        0x48, 0x8d, 0x44, 0x24, 0x10,        // lea rax,[rsp+16]
                        0x4c, 0x29, 0xd8,                    // sub rax,r11
                        0x49, 0x89, 0x42, 0x20,              // mov [r10+32],rax
                        0x41, 0xc7, 0x42, 0x28, 1, 0, 0, 0,  // mov dword [r10+40],1
                        0x5e, 0x5d,                          // pop rsi; pop rbp
                        0xb8, 1, 0, 0, 0,                    // mov eax,1
                        0xc3 });                             // ret
  code.Put(function, fn);

  // Between the stub and the helper: records RSP's place against 16 bytes at
  // the helper's entry (8 when the stub called it aligned), then goes on.
  P::Bytes check{ 0x48, 0x89, 0xe0,         // mov rax,rsp
                  0x83, 0xe0, 0x0f,         // and eax,0xf
                  0x49, 0xba };             // mov r10,&alignAtAsk
  P::Address(check, reinterpret_cast<std::uintptr_t>(&alignAtAsk));
  check.insert(check.end(), { 0x41, 0x89, 0x02, 0x48, 0xb8 });  // mov [r10],eax; mov rax,
  P::Address(check, reinterpret_cast<std::uintptr_t>(&FakeIsPersonsCopy));
  check.insert(check.end(), { 0xff, 0xe0 });  // jmp rax
  code.Put(checker, check);

  if (patched) {
    code.Put(stub, P::Stub(code.At(checker), code.At(function)));
    code.Put(function, P::Replacement(code.At(function), code.At(stub)));
  }
  code.Seal();
  return reinterpret_cast<Start>(code.At(function))(actor, target, group, fourth);
}

int main()
{
  // The bytes are the game's: the 1.6.1170 prologue as read, and only it.
  {
    std::array<std::uint8_t, P::kPrologue.size()> copy{};
    std::memcpy(copy.data(), P::kPrologue.data(), copy.size());
    CHECK(P::Matches(copy.data()));
    CHECK(copy[0] == 0x4c && copy[1] == 0x8b && copy[2] == 0xdc && copy[3] == 0x55 && copy[4] == 0x56);
    CHECK(copy[5] == 0x57);  // the moved bytes end where an instruction starts
    copy[4] ^= 1;
    CHECK(!P::Matches(copy.data()));
  }

  int actor = 0, target = 0, group = 0, fourth = 0;
  for (bool patched : { false, true })
    for (bool p : { false, true }) {
      personsCopy = p;
      const auto r = RunEntry(patched, &actor, &target, &group, &fourth);
      const bool refused = patched && p;
      std::printf("     patched %d person's copy %d -> %u\n", patched, p, r);
      CHECK((r & 0xff) == (refused ? 0u : 1u));
      CHECK(body.entered == (refused ? 0u : 1u));
      // Asked only when patched, once, of the actor, at an aligned call.
      CHECK(asks == (patched ? 1 : 0));
      if (patched) {
        CHECK(askedOf == &actor);
        CHECK(alignAtAsk == 8);
      }
      if (!refused) {
        // The body sees the call exactly as the caller made it.
        CHECK(body.rcx == reinterpret_cast<std::uintptr_t>(&actor));
        CHECK(body.rdx == reinterpret_cast<std::uintptr_t>(&target));
        CHECK(body.r8 == reinterpret_cast<std::uintptr_t>(&group));
        CHECK(body.r9 == reinterpret_cast<std::uintptr_t>(&fourth));
        CHECK(body.r11Off == 0);
      }
    }

  // The entry is replaced by one jump to the stub, and nothing else.
  const auto r = P::Replacement(0x1000, 0x2000);
  std::int32_t relative;
  std::memcpy(&relative, r.data() + 1, sizeof(relative));
  CHECK(r.size() == P::kMoved && r[0] == 0xe9 && 0x1000 + 5 + relative == 0x2000);
  bool rejected = false;
  try { P::Replacement(0x1000, 0x100000000ull); } catch (const std::runtime_error&) { rejected = true; }
  CHECK(rejected);
  CHECK(P::Stub(1, 2).size() <= 64);  // what PersonCombat.cpp's trampoline holds

  std::printf("%s\n", failed ? "FAIL" : "PASS all");
  return failed ? 1 : 0;
}
