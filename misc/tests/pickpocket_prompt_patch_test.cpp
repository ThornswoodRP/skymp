// Thornswood #8331: only a person's character offers Skyrim's Pickpocket
// line. See skyrim-platform/src/platform_lib/PickpocketPromptPatch.h.
//
// This runs the game's own window of 24716 (its bytes as the 1.6.1170
// executable has them, with only the player load, the sneak call and the
// sPickpocket load pointed at stand-ins on the same private page) before and
// after the patch, so what is checked is the very instruction stream the game
// would run, not its spelling. No game, DLL, user data or game assets are
// involved.
#include "PickpocketPromptPatch.h"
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

namespace P = PickpocketPromptPatch;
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
  void PutRelative(std::size_t at, std::uintptr_t target, std::size_t next)
  {
    const auto relative = std::int32_t(std::int64_t(target) - std::int64_t(At(next)));
    std::memcpy(memory + at, &relative, sizeof(relative));
  }
  void Run()
  {
#ifdef _WIN32
    DWORD previous;
    if (!VirtualProtect(memory, 4096, PAGE_EXECUTE_READ, &previous))
      throw std::runtime_error("cannot execute native fixture");
    FlushInstructionCache(GetCurrentProcess(), memory, 4096);
#else
    if (mprotect(memory, 4096, PROT_READ | PROT_EXEC)) throw std::runtime_error("cannot execute native fixture");
#endif
    reinterpret_cast<void (*)()>(memory)();
  }
private:
  std::uint8_t* memory;
};

// What the window reads: the actor's race at +0x1F8, its flags at +0x108
// (0x800000 allows pickpocketing), the actor's bits at +0xE8 (0x4000000 is
// the player's teammate).
struct alignas(16) Race { std::uint8_t bytes[0x110]{}; };
struct alignas(16) Actor { std::uint8_t bytes[0x200]{}; };
void SetRace(Actor& a, Race* r) { std::memcpy(a.bytes + 0x1f8, &r, sizeof(r)); }
void SetFlags(Race& r, std::uint32_t f) { std::memcpy(r.bytes + 0x108, &f, sizeof(f)); }
void SetBits(Actor& a, std::uint32_t b) { std::memcpy(a.bytes + 0xe8, &b, sizeof(b)); }

int player = 0;
bool sneaking = false;
bool person = false;
int sneakAsks = 0, personAsks = 0;
void* sneakAskedOf = nullptr;
void* personAskedOf = nullptr;

bool MS_ABI FakeSneak(void* who)
{
  ++sneakAsks;
  sneakAskedOf = who;
  return sneaking;
}
bool MS_ABI FakeIsPerson(void* actor)
{
  ++personAsks;
  personAskedOf = actor;
  return person;
}

struct Out { std::uint32_t path = 0, pad = 0; std::uint64_t rbx = 0, rsi = 0; };
constexpr std::uint64_t kRbxBefore = 0x0123456789abcdefull;
const char* const kPickpocketText = "Pickpocket";

struct Outcome { std::uint32_t path; std::uint64_t rbx; bool rsiKept; };

// path 1: where a race that cannot be pickpocketed goes (+0x307, no line while
// sneaking); path 2: the line is written (+0x337) with RBX the text.
Outcome RunWindow(bool patched, Actor& actor)
{
  Code code;
  Out out;
  sneakAsks = personAsks = 0;
  sneakAskedOf = personAskedOf = nullptr;

  constexpr std::size_t window = 0x40, stubs = 0x200, cells = 0x300;
  // GetActivateText's frame: aligned RSP with its outgoing 32 bytes, the
  // actor in RSI, RBX the caller's. RSI and RBX are the fixture caller's, so
  // they are kept and put back.
  P::Bytes entry{ 0x56, 0x53, 0x48, 0x83, 0xec, 0x28, 0x48, 0xbe };  // push rsi; push rbx; sub rsp,0x28; mov rsi,
  P::Address(entry, reinterpret_cast<std::uintptr_t>(&actor));
  entry.insert(entry.end(), { 0x48, 0xbb });  // mov rbx,
  P::Address(entry, kRbxBefore);
  entry.push_back(0xe9);
  code.Put(0, entry);
  code.PutRelative(entry.size(), code.At(window), entry.size() + 4);

  code.Put(window, P::Bytes(P::kWindow.begin(), P::kWindow.end()));
  // The cells the window loads from: the player, and sPickpocket's text.
  P::Bytes playerCell, textCell;
  P::Address(playerCell, reinterpret_cast<std::uintptr_t>(&player));
  P::Address(textCell, reinterpret_cast<std::uintptr_t>(kPickpocketText));
  code.Put(cells, playerCell);
  code.Put(cells + 8, textCell);
  code.PutRelative(window + 3, code.At(cells), window + 7);
  code.Put(stubs, [] { P::Bytes b; P::Jump(b, reinterpret_cast<std::uintptr_t>(&FakeSneak)); return b; }());
  code.PutRelative(window + P::kSneakCall + 1, code.At(stubs), window + P::kSneakCall + 5);
  code.PutRelative(window + P::kSite + 3, code.At(cells + 8), window + P::kSite + 7);

  for (std::uint32_t path : { 1u, 2u }) {
    P::Bytes finish{ 0x49, 0xba };  // mov r10,&out
    P::Address(finish, reinterpret_cast<std::uintptr_t>(&out));
    finish.insert(finish.end(), { 0x41, 0xc7, 0x02, std::uint8_t(path), 0, 0, 0,  // mov dword [r10],path
                                  0x49, 0x89, 0x5a, 0x08,                        // mov [r10+8],rbx
                                  0x49, 0x89, 0x72, 0x10,                        // mov [r10+16],rsi
                                  0x48, 0x83, 0xc4, 0x28, 0x5b, 0x5e, 0xc3 });   // add rsp,0x28; pop rbx; pop rsi; ret
    if (finish.size() > P::kWrite - P::kNoLine) throw std::runtime_error("finish block too long");
    code.Put(window + (path == 1 ? P::kNoLine : P::kWrite), finish);
  }

  CHECK(P::SneakCall(code.At(window)) == code.At(stubs));
  CHECK(P::PickpocketText(code.At(window)) == code.At(cells + 8));
  if (patched) {
    const auto stub = P::Stub(reinterpret_cast<std::uintptr_t>(&FakeIsPerson), P::PickpocketText(code.At(window)),
                              code.At(window + P::kNoLine), code.At(window + P::kWrite));
    code.Put(stubs + 0x20, stub);
    code.Put(window + P::kSite, P::Replacement(code.At(window), code.At(stubs + 0x20)));
  }
  code.Run();
  CHECK(sneakAsks == 1 && sneakAskedOf == &player);
  return { out.path, out.rbx, out.rsi == reinterpret_cast<std::uintptr_t>(&actor) };
}

int main()
{
  // The window is the game's: every branch lands where the listing says.
  CHECK(0x10 + P::kWindow[0x0f] == P::kNoLine);           // not sneaking
  CHECK(0x25 + P::kWindow[0x24] == P::kNoLine);           // race cannot be pickpocketed
  CHECK(0x32 + P::kWindow[0x31] == P::kNoLine);           // a teammate
  CHECK(P::kSite + P::kSiteSize + P::kWindow[0x3a] == P::kWrite);  // on to the write
  CHECK(P::kWindowOffset + P::kNoLine == 0x307 && P::kWindowOffset + P::kWrite == 0x337);
  CHECK(P::kWindow[P::kSite] == 0x48 && P::kWindow[P::kSite + 1] == 0x8b && P::kWindow[P::kSite + 2] == 0x1d);
  {
    // At the game's own address: the sneak call is 24917 and the site loads
    // sPickpocket's text (setting id 376984, its value at +8).
    const std::uintptr_t base = 0x140000000, window = base + 0x3b9f40 + P::kWindowOffset;
    std::array<std::uint8_t, P::kWindow.size()> copy{};
    std::memcpy(copy.data(), P::kWindow.data(), copy.size());
    CHECK(P::Matches(copy.data()));
    const auto at = reinterpret_cast<std::uintptr_t>(copy.data());
    CHECK(P::SneakCall(at) - at + window == base + 0x3c59e0);
    CHECK(P::PickpocketText(at) - at + window == base + 0x2009ea0);
    copy[P::kSite + 3] ^= 1;
    CHECK(!P::Matches(copy.data()));
  }

  Race playable, child;
  SetFlags(playable, 0x800000);
  SetFlags(child, 0);
  for (bool patched : { false, true })
    for (bool s : { false, true })
      for (bool allows : { false, true })
        for (bool teammate : { false, true })
          for (bool p : { false, true }) {
            Actor actor;
            SetRace(actor, allows ? &playable : &child);
            SetBits(actor, teammate ? 0x4000000u : 0x2000000u);
            sneaking = s;
            person = p;
            const auto o = RunWindow(patched, actor);
            const bool gameSays = s && allows && !teammate;
            const bool line = gameSays && (!patched || p);
            std::printf("     patched %d sneaking %d race allows %d teammate %d person %d -> path %u\n",
                        patched, s, allows, teammate, p, o.path);
            CHECK(o.path == (line ? 2u : 1u));
            CHECK(o.rbx == (line ? reinterpret_cast<std::uint64_t>(kPickpocketText) : kRbxBefore));
            CHECK(o.rsiKept);
            // Asked only once the game's own three checks pass, of the actor.
            CHECK(personAsks == ((patched && gameSays) ? 1 : 0));
            if (personAsks) CHECK(personAskedOf == &actor);
          }

  // The site is replaced by a jump to the stub and nops, and nothing else.
  const auto r = P::Replacement(0x1000, 0x2000);
  std::int32_t relative;
  std::memcpy(&relative, r.data() + 1, sizeof(relative));
  CHECK(r.size() == P::kSiteSize && r[0] == 0xe9 && 0x1000 + P::kSite + 5 + relative == 0x2000);
  for (std::size_t i = 5; i < r.size(); ++i) CHECK(r[i] == 0x90);
  bool rejected = false;
  try { P::Replacement(0x1000, 0x100000000ull); } catch (const std::runtime_error&) { rejected = true; }
  CHECK(rejected);
  CHECK(P::Stub(1, 2, 3, 4).size() <= 64);  // what PickpocketPrompt.cpp's trampoline holds

  std::printf("%s\n", failed ? "FAIL" : "PASS all");
  return failed ? 1 : 0;
}
