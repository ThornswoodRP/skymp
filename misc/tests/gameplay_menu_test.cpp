#include "GameplayMenuPolicy.h"
#include "GameplayMenuPatches.h"
#include "SleepWaitChoice.h"
#include <array>
#include <cstddef>
#include <cstring>
#include <cstdio>
#include <string_view>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#define MS_ABI
#else
#include <sys/mman.h>
#define MS_ABI __attribute__((ms_abi))
#endif

namespace P = GameplayMenuPolicy;
int failed = 0;
#define CHECK(x) do { if (!(x)) { ++failed; std::printf("FAIL line %d: %s\n", __LINE__, #x); } } while (0)

struct Menu { std::uint32_t flags; };

// Execute the SAME emitted x64 stubs the native installer uses, rather than
// comparing their spelling. Only these private fixture pages are executable;
// no game, DLL, user data, process attachment or game assets are involved.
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
  void Put(std::size_t at, const GameplayMenuPatches::Bytes& bytes)
  {
    if (at + bytes.size() > 4096) throw std::runtime_error("native fixture is too large");
    std::memcpy(memory + at, bytes.data(), bytes.size());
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

int helperCalls = 0, helperResult = 37;
void* expectedMessage = nullptr;
int MS_ABI OriginalShow(Menu* menu, void* message)
{
  ++helperCalls;
  CHECK(message == expectedMessage);
  return P::Show(true, [&] {
    menu->flags |= P::Pauses | P::FrozenBackground;
    return helperResult;
  }, [&] { return menu->flags; }, [&](std::uint32_t flags) { menu->flags = flags; });
}

void Thunks()
{
  namespace A = GameplayMenuPatches;
  struct Output { std::uint32_t result = 0, zero = 0; std::uint64_t r11 = 0; };
  for (int result : { 1, 37 }) {
    Code code;
    Menu menu{ 4 | (1u << 24) };
    int message = 0;
    Output out;
    expectedMessage = &message;
    helperCalls = 0;
    helperResult = result;
    // A native call site has aligned RSP and 32 bytes of shadow space. The
    // show stub must add exactly one helper return address and retain EAX/ZF.
    A::Bytes entry{ 0x48, 0x83, 0xec, 0x28, 0x48, 0xb9 };
    A::Address(entry, reinterpret_cast<std::uintptr_t>(&menu));
    entry.insert(entry.end(), { 0x48, 0xba });
    A::Address(entry, reinterpret_cast<std::uintptr_t>(&message));
    A::Jump(entry, code.At(0x100));
    code.Put(0, entry);
    code.Put(0x100, A::Show(reinterpret_cast<std::uintptr_t>(&OriginalShow), code.At(0x200)));
    A::Bytes resume{ 0x49, 0xba };
    A::Address(resume, reinterpret_cast<std::uintptr_t>(&out));
    resume.insert(resume.end(), { 0x41, 0x89, 0x02, 0x41, 0x0f, 0x94, 0x42, 4,
                                  0x48, 0x83, 0xc4, 0x28, 0xc3 });
    code.Put(0x200, resume);
    code.Run();
    CHECK(helperCalls == 1);
    CHECK(out.result == std::uint32_t(result));
    CHECK(out.zero == std::uint32_t(result == 1));
    CHECK(menu.flags == (4 | (1u << 24)));
  }

  for (bool stats : { false, true }) for (std::uint32_t enabled : { 0u, 1u }) {
    Code code;
    alignas(16) std::array<std::uint8_t, 0x2b0> menu{};
    constexpr std::uint32_t flags = 4 | 0x100 | (1u << 24);
    std::memcpy(menu.data() + 0x1c, &flags, sizeof(flags));
    Output out;
    constexpr std::uint64_t savedR11 = 0x123456789abcdef0;
    A::Bytes entry{ 0x56, 0x48, 0xbe }; // preserve the caller's RSI
    A::Address(entry, reinterpret_cast<std::uintptr_t>(menu.data()));
    entry.insert(entry.end(), { 0x49, 0xbb });
    A::Address(entry, savedR11);
    entry.push_back(0xb8);
    for (unsigned i = 0; i < 4; ++i) entry.push_back(std::uint8_t(flags >> (8 * i)));
    A::Jump(entry, code.At(0x100));
    code.Put(0, entry);
    code.Put(0x100, A::Background(reinterpret_cast<std::uintptr_t>(&enabled), code.At(0x200), stats));
    A::Bytes resume;
    if (!stats) resume.insert(resume.end(), { 0x89, 0x46, 0x1c }); // native Map store
    resume.insert(resume.end(), { 0x49, 0xba });
    A::Address(resume, reinterpret_cast<std::uintptr_t>(&out));
    resume.insert(resume.end(), { 0x41, 0x0f, 0x94, 0x42, 4, 0x4d, 0x89, 0x5a, 8, 0x5e, 0xc3 });
    code.Put(0x200, resume);
    code.Run();
    std::uint32_t got;
    std::memcpy(&got, menu.data() + 0x1c, sizeof(got));
    CHECK(got == (enabled ? flags : flags | P::FrozenBackground));
    CHECK(out.r11 == savedR11);
    if (stats) CHECK(out.zero == 1); // displaced CMP [RSI+2A8],0 was replayed
  }
  for (std::uint32_t enabled : { 0u, 1u }) for (std::uint8_t mode : { 0, 1 }) {
    Code code;
    Output out;
    constexpr std::uint64_t savedR11 = 0x13579bdf02468ace;
    A::Bytes entry{ 0x49, 0xbb };
    A::Address(entry, savedR11);
    entry.insert(entry.end(), { 0xb0, mode }); // native thread-mode result AL
    A::Jump(entry, code.At(0x100));
    code.Put(0, entry);
    code.Put(0x100, A::StatsInput(reinterpret_cast<std::uintptr_t>(&enabled), code.At(0x200), code.At(0x300)));
    for (std::uint32_t blocked : { 0u, 1u }) {
      A::Bytes finish{ 0x49, 0xba };
      A::Address(finish, reinterpret_cast<std::uintptr_t>(&out));
      finish.insert(finish.end(), { 0x41, 0xc7, 0x02, std::uint8_t(blocked), 0, 0, 0,
                                    0x4d, 0x89, 0x5a, 8, 0xc3 });
      code.Put(blocked ? 0x300 : 0x200, finish);
    }
    code.Run();
    CHECK(out.result == std::uint32_t(!enabled && mode));
    CHECK(out.r11 == savedR11);
  }
  // Thornswood #6712: a bed press. The game's sleep branch only offline and
  // only for a bed; a live world, or any other furniture, uses the furniture.
  for (std::uint32_t enabled : { 0u, 1u }) for (std::uint8_t bed : { 0, 1 }) {
    Code code;
    Output out;
    constexpr std::uint64_t savedR11 = 0x0f1e2d3c4b5a6978;
    A::Bytes entry{ 0x49, 0xbb };
    A::Address(entry, savedR11);
    entry.insert(entry.end(), { 0xb0, bed }); // 17410's answer in AL
    A::Jump(entry, code.At(0x100));
    code.Put(0, entry);
    code.Put(0x100, A::BedPress(reinterpret_cast<std::uintptr_t>(&enabled),
                                code.At(0x200), code.At(0x300)));
    for (std::uint32_t furniture : { 0u, 1u }) {
      A::Bytes finish{ 0x49, 0xba };
      A::Address(finish, reinterpret_cast<std::uintptr_t>(&out));
      finish.insert(finish.end(), { 0x41, 0xc7, 0x02, std::uint8_t(furniture + 1), 0, 0, 0,
                                    0x4d, 0x89, 0x5a, 8, 0xc3 });
      code.Put(furniture ? 0x300 : 0x200, finish);
    }
    code.Run();
    CHECK(out.result == ((bed && !enabled) ? 1u : 2u));
    CHECK(out.r11 == savedR11);
  }
  // The window is the game's: its marker call lands on 17410, and the two
  // branches are the bytes after the JE and its target (17420+0x105, +0x185).
  {
    const auto window = std::uintptr_t(0x140269ce7);
    std::array<std::uint8_t, sizeof(A::kBedWindow)> copy{};
    std::memcpy(copy.data(), A::kBedWindow, copy.size());
    CHECK(A::BedWindowMatches(copy.data()));
    const auto at = reinterpret_cast<std::uintptr_t>(copy.data());
    CHECK(A::BedMarkerCallTarget(at) - at + window == 0x140269490);
    std::int32_t rel;
    std::memcpy(&rel, A::kBedWindow + A::kBedSite + 4, sizeof(rel));
    CHECK(A::kBedSite + A::kBedSiteSize == A::kBedSleep);
    CHECK(A::kBedSleep + std::size_t(rel) == A::kBedFurniture);
    CHECK(window + A::kBedSleep == 0x140269d05 && window + A::kBedFurniture == 0x140269d85);
    copy[A::kBedSite + 1] ^= 1;
    CHECK(!A::BedWindowMatches(copy.data()));
  }
  // Thornswood #8997: a movement key while lying in a bed. The game's own
  // compare is "sit/sleep state is 3"; in a live world it is "3 or 7" and
  // nothing else, and the rest of the state word does not matter.
  for (std::uint32_t enabled : { 0u, 1u }) for (std::uint32_t state = 0; state < 16; ++state)
    for (std::uint32_t other : { 0u, 0xfffc3fffu, 0x00012345u & 0xfffc3fffu }) {
    Code code;
    Output out;
    constexpr std::uint64_t savedR11 = 0x0f1e2d3c4b5a6978;
    A::Bytes entry{ 0x49, 0xbb };
    A::Address(entry, savedR11);
    const std::uint32_t word = other | (state << 14);
    entry.push_back(0xb8); // mov eax, the actor's state word
    for (unsigned i = 0; i < 4; ++i) entry.push_back(std::uint8_t(word >> (i * 8)));
    A::Jump(entry, code.At(0x100));
    code.Put(0, entry);
    code.Put(0x100, A::GetUpOnMove(reinterpret_cast<std::uintptr_t>(&enabled), code.At(0x200)));
    A::Bytes finish{ 0x49, 0xba };
    A::Address(finish, reinterpret_cast<std::uintptr_t>(&out));
    // setz cl; movzx ecx,cl; mov [r10],ecx; mov [r10+8],r11; ret
    finish.insert(finish.end(), { 0x0f, 0x94, 0xc1, 0x0f, 0xb6, 0xc9, 0x41, 0x89, 0x0a,
                                  0x4d, 0x89, 0x5a, 8, 0xc3 });
    code.Put(0x200, finish);
    code.Run();
    const bool getsUp = state == 3 || (enabled && state == 7);
    CHECK(out.result == std::uint32_t(getsUp));
    CHECK(out.r11 == savedR11);
  }
  // The window is the game's: its call lands on 17965 (Actor::IsOnMount),
  // the replaced bytes are the AND and the CMP, and the JNE follows them.
  {
    const auto window = std::uintptr_t(0x140732c85);
    std::array<std::uint8_t, sizeof(A::kGetUpWindow)> copy{};
    std::memcpy(copy.data(), A::kGetUpWindow, copy.size());
    CHECK(A::GetUpWindowMatches(copy.data()));
    const auto at = reinterpret_cast<std::uintptr_t>(copy.data());
    CHECK(A::GetUpMountCallTarget(at) - at + window == 0x140280270);
    CHECK(copy[A::kGetUpSite] == 0x25 && copy[A::kGetUpSite + 5] == 0x3d);
    CHECK(A::kGetUpSite + A::kGetUpSiteSize == A::kGetUpResume);
    CHECK(copy[A::kGetUpResume] == 0x0f && copy[A::kGetUpResume + 1] == 0x85);
    CHECK(A::kGetUpResume + 6 == sizeof(A::kGetUpWindow));
    CHECK(window + A::kGetUpSite == 0x140732c9b && window + A::kGetUpResume == 0x140732ca5);
    copy[A::kGetUpSite + 3] ^= 1;
    CHECK(!A::GetUpWindowMatches(copy.data()));
  }
  // Thornswood #9545: one key handed to one of the character's handlers. With
  // no menu taking the keys the game's own test decides alone. Under a menu a
  // handler hears only of a button let go: no press, no held key, no wheel (a
  // button with a value), no mouse move and no thumbstick.
  struct Handler { std::uint64_t table = 0; std::uint8_t on = 0, pad[7]{}; };
  struct Event { std::uint8_t start[0xc]{}; std::uint32_t kind = 0; std::uint8_t mid[0x18]{}; float value = 0, held = 0; };
  static_assert(offsetof(Handler, on) == 8 && offsetof(Event, kind) == 0xc);
  static_assert(offsetof(Event, value) == 0x28 && offsetof(Event, held) == 0x2c);
  for (std::uint32_t menuUp : { 0u, 1u }) for (std::uint8_t on : { 0, 1 })
    for (std::uint32_t kind : { 0u, 1u, 2u, 3u }) for (float value : { 0.f, 0.5f, 1.f })
    for (float held : { 0.f, 0.75f }) {
    Code code;
    Output out;
    Handler handler;
    handler.on = on;
    Event event;
    event.kind = kind;
    event.value = value;
    event.held = held;
    constexpr std::uint64_t savedR11 = 0x0f1e2d3c4b5a6978;
    A::Bytes entry{ 0x56, 0x41, 0x56, 0x48, 0xbe }; // push rsi; push r14; mov rsi, the handler
    A::Address(entry, reinterpret_cast<std::uintptr_t>(&handler));
    entry.insert(entry.end(), { 0x49, 0xbe });
    A::Address(entry, reinterpret_cast<std::uintptr_t>(&event));
    entry.insert(entry.end(), { 0x49, 0xbb });
    A::Address(entry, savedR11);
    A::Jump(entry, code.At(0x100));
    code.Put(0, entry);
    code.Put(0x100, A::ControlsUnderMenu(reinterpret_cast<std::uintptr_t>(&menuUp),
                                         code.At(0x200), code.At(0x300)));
    for (std::uint32_t passedOver : { 0u, 1u }) {
      A::Bytes finish{ 0x49, 0xba };
      A::Address(finish, reinterpret_cast<std::uintptr_t>(&out));
      finish.insert(finish.end(), { 0x41, 0xc7, 0x02, std::uint8_t(passedOver + 1), 0, 0, 0,
                                    0x4d, 0x89, 0x5a, 8, 0x41, 0x5e, 0x5e, 0xc3 });
      code.Put(passedOver ? 0x300 : 0x200, finish);
    }
    code.Run();
    const bool asked = on && (!menuUp || (kind == 0 && value == 0.f));
    CHECK(out.result == (asked ? 1u : 2u));
    CHECK(out.r11 == savedR11);
  }
  // The window is the game's: the replaced bytes are the CMP and the JE, the
  // handler is asked right after them, and the JE's target passes it over.
  {
    const auto window = std::uintptr_t(0x14079ab74);
    std::array<std::uint8_t, sizeof(A::kControlsWindow)> copy{};
    std::memcpy(copy.data(), A::kControlsWindow, copy.size());
    CHECK(A::ControlsWindowMatches(copy.data()));
    std::int32_t rel;
    std::memcpy(&rel, A::kControlsWindow + A::kControlsSite + 6, sizeof(rel));
    CHECK(copy[A::kControlsSite] == 0x80 && copy[A::kControlsSite + 4] == 0x0f && copy[A::kControlsSite + 5] == 0x84);
    CHECK(A::kControlsSite + A::kControlsSiteSize == A::kControlsAsk);
    CHECK(A::kControlsAsk + std::size_t(rel) == A::kControlsPassOver);
    CHECK(window + A::kControlsAsk == 0x14079ab81 && window + A::kControlsPassOver == 0x14079ac35);
    copy[A::kControlsSite + 2] ^= 1;
    CHECK(!A::ControlsWindowMatches(copy.data()));
  }
  auto branch = A::Branch(0xe9, 0x1000, 0x2000, 6);
  std::int32_t relative;
  std::memcpy(&relative, branch.data() + 1, sizeof(relative));
  CHECK(branch[0] == 0xe9 && branch[5] == 0x90 && 0x1005 + relative == 0x2000);
  bool rejected = false;
  try { A::Branch(0xe9, 0x1000, 0x100000000ull, 5); } catch (const std::runtime_error&) { rejected = true; }
  CHECK(rejected);
}

struct Hours { int hours; int marker; };
int sleepOk = 0, sleepCancel = 0, skippedSeconds = 0, sleepPause = 0, sleepMarker = 0;
int unknownSleep = 0;
void NativeSleepOk(const Hours& args)
{
  ++sleepOk;
  ++sleepPause;
  skippedSeconds += args.hours * 3600;
  sleepMarker = args.marker;
}
void NativeSleepCancel(const Hours& args) { ++sleepCancel; sleepMarker = args.marker; }
void SleepWrapper(const Hours&) {}
// Deliberately different observable behavior: MSVC /OPT:ICF is allowed to
// merge empty functions, which would make the unknown slot equal Wrapper.
void UnknownSleep(const Hours& args) { ++unknownSleep; sleepMarker = args.marker; }

void SleepChoices()
{
  SleepWaitChoice<Hours> choice;
  using Callback = SleepWaitChoice<Hours>::Callback;
  Callback* slot = NativeSleepOk;
  CHECK(choice.Bind(&slot, NativeSleepOk, NativeSleepCancel, SleepWrapper, true, true));
  CHECK(slot == SleepWrapper);
  CHECK(choice.Bind(&slot, NativeSleepOk, NativeSleepCancel, SleepWrapper, true, true)); // never recapture wrapper
  const Hours args{ 2, 123 };
  int hidden = 0, notes = 0;
  CHECK(choice.Run(args, true, true, [&] { ++hidden; }, [&] { ++notes; }));
  CHECK(sleepOk == 0 && skippedSeconds == 0 && sleepPause == 0);
  CHECK(sleepCancel == 1 && sleepMarker == 123 && notes == 1 && hidden == 0);
  sleepOk = sleepCancel = skippedSeconds = sleepPause = notes = hidden = 0;
  CHECK(choice.Run(args, false, true, [&] { ++hidden; }, [&] { ++notes; }));
  CHECK(sleepOk == 1 && skippedSeconds == 7200 && sleepPause == 1 && sleepMarker == 123);
  CHECK(sleepCancel == 0 && notes == 0 && hidden == 0); // exact original offline behavior
  sleepOk = sleepCancel = skippedSeconds = sleepPause = notes = hidden = 0;
  CHECK(choice.Run(args, true, false, [&] { ++hidden; }, [&] { ++notes; }));
  CHECK(sleepOk == 0 && sleepCancel == 0 && skippedSeconds == 0 && sleepPause == 0);
  CHECK(hidden == 1 && notes == 1); // changed Cancel: safe queue-hide, never OK
  Callback* unknown = UnknownSleep;
  CHECK(!choice.Bind(&unknown, NativeSleepOk, NativeSleepCancel, SleepWrapper, true, true));
  CHECK(unknown == UnknownSleep);
  CHECK(unknownSleep == 0);
  Callback* known = NativeSleepOk;
  CHECK(!choice.Bind(&known, NativeSleepOk, NativeSleepCancel, SleepWrapper, false, true));
  CHECK(!choice.Bind(&known, NativeSleepOk, NativeSleepCancel, SleepWrapper, true, false));
  CHECK(known == NativeSleepOk);
  CHECK(!choice.Bind(nullptr, NativeSleepOk, NativeSleepCancel, SleepWrapper, true, true));
  SleepWaitChoice<Hours> unbound;
  CHECK(!unbound.Bind(&slot, NativeSleepOk, NativeSleepCancel, SleepWrapper, true, true));
  CHECK(!unbound.Run(args, true, true, [&] { ++hidden; }, [&] { ++notes; }));

  // The actual handoff helper covers a supported or unknown picker opened
  // offline before CreateClient. Hide runs before the one messages pass;
  // movie/input is permitted only after the native close removed the picker.
  for (bool supported : { false, true }) {
    SleepWaitHandoff handoff;
    SleepWaitChoice<Hours> preopened;
    Callback* oldSlot = supported ? NativeSleepOk : UnknownSleep;
    const bool bound = preopened.Bind(&oldSlot, NativeSleepOk, NativeSleepCancel,
      SleepWrapper, true, true);
    CHECK(bound == supported);
    bool open = true, hideQueued = false;
    int pauses = 1, hideRequests = 0;
    auto hide = [&] { hideQueued = true; ++hideRequests; };
    handoff.BeforeMessages(false, open, hide);
    CHECK(handoff.AllowMovies(open) && hideRequests == 0);
    handoff.BeforeMessages(true, open, hide);
    CHECK(hideQueued && hideRequests == 1);
    CHECK(!handoff.AllowMovies(open)); // no callback if Hide has not run
    if (hideQueued) { open = false; --pauses; } // ordinary native Hide in messages
    CHECK(handoff.AllowMovies(open) && pauses == 0);
    handoff.BeforeMessages(true, open, hide);
    CHECK(hideRequests == 1); // no repeated hide/counter decrement
    CHECK(handoff.AllowMovies(open));
  }
}

// Thornswood #9545: which open menus take the keys from the character.
void KeysUnderMenus()
{
  P::MenusTakingKeys keys;
  std::array<int, 3> menus{};
  const void *inventory = &menus[0], *box = &menus[1], *hud = &menus[2];
  std::array<bool, 3> open{};
  auto up = [&] {
    return keys.Update([&](const void* menu) { return open[std::size_t(static_cast<const int*>(menu) - menus.data())]; });
  };
  constexpr std::uint32_t other = 4;
  CHECK(!up());
  open[2] = true; // the HUD never paused the game
  keys.Shown(hud, other, P::Flags(other, true));
  CHECK(!up());
  open[0] = true;
  keys.Shown(inventory, other | P::Pauses, P::Flags(other | P::Pauses, true));
  CHECK(up());
  CHECK(up()); // for as long as it stands open
  open[1] = true; // a message box over it
  keys.Shown(box, P::Pauses, P::Flags(P::Pauses, true));
  open[0] = false;
  CHECK(up()); // the box alone still takes them
  open[1] = false;
  CHECK(!up());
  open[0] = true;
  CHECK(!up()); // a closed menu is not remembered: it comes back by a Show
  open[0] = false;
  keys.Shown(inventory, P::Pauses, P::Flags(P::Pauses, true));
  CHECK(!up()); // a Show the menu refused never stood open
  open[0] = true; // offline, or the face menu: the game's own pause does it
  keys.Shown(inventory, P::Pauses, P::Flags(P::Pauses, false));
  CHECK(!up());
  keys.Shown(inventory, P::Pauses, P::Flags(P::Pauses, true));
  keys.Shown(inventory, other, P::Flags(other, true)); // the address used again by a menu that never paused
  CHECK(!up());
}

int main()
{
  // Every unrelated bit, including cursor/modal and freeze-frame screenshot
  // pause, must survive. Native pause and background-freeze are different bits.
  constexpr auto unrelated = ~(P::Pauses | P::FrozenBackground);
  constexpr std::array names = { "TweenMenu", "InventoryMenu", "MagicMenu",
    "MapMenu", "StatsMenu", "MessageBoxMenu", "Console", "CustomMenu" };
  for (std::string_view name : names) {
    Menu m{ unrelated };
    int calls = 0, pauses = 0;
    // The creator and PostCreate have already returned. The original Show
    // callback can still set pause/freeze, as Stats does in the actual game.
    auto result = P::Show(true, [&] {
      ++calls;
      m.flags |= P::Pauses | P::FrozenBackground;
      return 37;
    }, [&] { return m.flags; }, [&](std::uint32_t flags) { m.flags = flags; });
    pauses += (m.flags & P::Pauses) != 0;
    CHECK(result == 37 && calls == 1);
    CHECK(m.flags == unrelated);
    CHECK(pauses == 0);
    pauses -= (m.flags & P::Pauses) != 0;
    CHECK(pauses == 0);
    std::printf("checked %.*s\n", int(name.size()), name.data());
  }

  // The face menu keeps its pause and background in a live world: its camera
  // comes round to the character's front only while the game is paused
  // (Thornswood #6979). The live menus beside it still lose theirs.
  CHECK(P::KeepsPause("RaceSex Menu"));
  for (std::string_view name : names) CHECK(!P::KeepsPause(name));
  CHECK(!P::KeepsPause("RaceSex"));
  CHECK(P::Unpauses(true, "InventoryMenu") && !P::Unpauses(false, "InventoryMenu"));
  CHECK(!P::Unpauses(true, "RaceSex Menu") && !P::Unpauses(false, "RaceSex Menu"));
  CHECK(!P::KeepsPause(""));
  for (std::string_view name : { "Console", "Console Native UI Menu" }) {
    CHECK(!P::BlocksConsole(false, name));
    CHECK(P::BlocksConsole(true, name));
  }
  CHECK(!P::BlocksConsole(true, "Console Help"));
  CHECK(!P::BlocksConsole(true, "InventoryMenu"));
  CHECK(!P::BlocksConsole(true, ""));
  {
    Menu face{ unrelated };
    int pauses = 0;
    P::Show(P::Unpauses(true, "RaceSex Menu"), [&] {
      face.flags |= P::Pauses | P::FrozenBackground;
      return 1;
    }, [&] { return face.flags; }, [&](std::uint32_t flags) { face.flags = flags; });
    pauses += (face.flags & P::Pauses) != 0;
    CHECK(face.flags == 0xffffffffu);
    CHECK(pauses == 1);
    pauses -= (face.flags & P::Pauses) != 0;
    CHECK(pauses == 0);
    std::printf("checked RaceSex Menu keeps its pause\n");
  }

  // Offline and unloaded-world paths keep all flags and balanced counts.
  Menu offline{ unrelated };
  int count = 0;
  P::Show(false, [&] { offline.flags |= P::Pauses | P::FrozenBackground; return 0; },
    [&] { return offline.flags; }, [&](std::uint32_t flags) { offline.flags = flags; });
  CHECK(offline.flags == 0xffffffffu);
  count += (offline.flags & P::Pauses) != 0;
  CHECK(count == 1);
  count -= (offline.flags & P::Pauses) != 0;
  CHECK(count == 0);

  P::Session session;
  CHECK(!session.Update(false, false, false));
  CHECK(!session.Update(true, false, false)); // connection at the title/loading screen
  CHECK(session.Update(true, true, true));
  CHECK(session.Update(false, true, false)); // 3D rebuild is not a world unload
  CHECK(session.Update(true, true, true));
  CHECK(session.Update(false, true, true)); // destroy/recreate while a world is live
  CHECK(!session.Update(false, false, false)); // explicit end plus world unload
  CHECK(!session.Update(false, true, true)); // later offline world is not latched
  P::World world;
  world.Request(true); // CreateClient can precede the initial title Show.
  world.Title();
  CHECK(!world.Eligible(true, true)); // even stale player 3D is not a world
  world.Loaded(true);
  CHECK(world.Eligible(true, false));
  world.Request(false);
  CHECK(world.Eligible(true, false)); // live world survives destroy/recreate
  CHECK(world.Eligible(false, false)); // no unload event: temporary 3D loss
  CHECK(world.Eligible(true, false));
  world.Title();
  world.Loaded(true);
  CHECK(!world.Eligible(true, false)); // explicit destroy/title then offline
  world.Request(true);
  world.Loading();
  CHECK(!world.Eligible(true, false));
  world.Loaded(false);
  CHECK(!world.Eligible(true, false));
  world.Loaded(true);
  CHECK(world.Eligible(true, false)); // loading must not discard a request
  P::World replacement;
  replacement.Request(true);
  replacement.Loaded(true);
  CHECK(replacement.Eligible(true, false));
  replacement.Request(false);
  CHECK(replacement.Eligible(true, false));
  replacement.Loading();
  replacement.Loaded(true); // both notifications before the next owner pass
  CHECK(!replacement.Eligible(true, false));
  P::World cold;
  cold.Request(true);
  cold.Title();
  CHECK(!cold.Eligible(false, true));
  cold.Request(false); // destroyed before any live world existed
  cold.Loaded(true); // NewGame before another owner pass
  CHECK(!cold.Eligible(true, false));
  // Thornswood #9522: a character brought back from the main menu by a
  // move. Leaving closes the connection and quits to the title; the pick
  // connects again and the client moves the character in with no load.
  P::World moved;
  moved.Request(true);
  moved.Loaded(true);
  CHECK(moved.Eligible(true, false));
  moved.Request(false);
  moved.Title();
  moved.Request(true);
  CHECK(!moved.Eligible(true, true));
  CHECK(!moved.Eligible(true, false)); // no load follows a move: not live alone
  moved.Loaded(true); // mpClientPlugin.worldEntered on the arrival
  CHECK(moved.Eligible(true, false));
  moved.Loaded(true); // a second arrival on the same connection changes nothing
  CHECK(moved.Eligible(true, false));
  Thunks();
  KeysUnderMenus();
  CHECK(!P::PostLoadSucceeded(nullptr));
  std::printf("checking SKSE PostLoad success encoded as pointer value 1\n");
  std::fflush(stdout);
  CHECK(P::PostLoadSucceeded(reinterpret_cast<void*>(std::uintptr_t(1))));
  SleepChoices();
  std::printf("%d failures\n", failed);
  return failed ? 1 : 0;
}
