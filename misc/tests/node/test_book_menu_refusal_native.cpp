// Thornswood #8872: the game does not open a book record the scripts took
// over, and they hear which copy was read.
// See skyrim-platform/src/platform_lib/BookMenuRefusal.h.
//
// Lays calls to OpenBookMenu out where 1.6.1170's functions stand and checks
// which layouts the install accepts, then what an open does. No game, DLL,
// user data or game assets are involved: the layouts are made here, so this
// does not show that the game's own code is laid out so. The install checks
// that in the game.
#include "BookMenuRefusal.h"
#include <cstdio>

namespace B = BookMenuRefusal;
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

// Where the functions stand in 1.6.1170, from the Address Library.
constexpr std::uintptr_t kText = 0x1000;
constexpr std::uintptr_t kTextEnd = 0x930000;
constexpr std::uintptr_t kOpenBookMenu = 0x8f1400;
constexpr std::uintptr_t kWorld = 0x27a996;
constexpr std::uintptr_t kMenu1 = 0x8fd817;
constexpr std::uintptr_t kMenu2 = 0x92f798;
constexpr B::Ranges kRanges{ {
  { 0x27a810, 0x27aa50 },
  { 0x8fd6e0, 0x8fd9f0 },
  { 0x92f640, 0x92f870 },
} };

struct Code
{
  std::vector<std::uint8_t> bytes =
    std::vector<std::uint8_t>(kTextEnd - kText, 0xcc);

  void Put(std::uintptr_t at, std::uint8_t op, std::uintptr_t target)
  {
    const auto rel = static_cast<std::int32_t>(
      static_cast<std::intptr_t>(target) - static_cast<std::intptr_t>(at + 5));
    bytes[at - kText] = op;
    std::memcpy(&bytes[at - kText + 1], &rel, sizeof(rel));
  }

  void Wipe(std::uintptr_t at) { std::memset(&bytes[at - kText], 0xcc, 5); }

  bool Find(B::Sites& sites) const
  {
    return B::FindSites(bytes.data(), bytes.size(), kText, kOpenBookMenu,
                        kRanges, sites);
  }
};

void TestSites()
{
  Code code;
  code.Put(kWorld, 0xe8, kOpenBookMenu);
  code.Put(kMenu1, 0xe8, kOpenBookMenu);
  code.Put(kMenu2, 0xe8, kOpenBookMenu);
  // A call of the function beside it is not one of a book's.
  code.Put(0x8fd900, 0xe8, kOpenBookMenu + 0x260);

  B::Sites sites{};
  CHECK(code.Find(sites));
  CHECK(sites[0] == kWorld);
  CHECK(sites[1] == kMenu1);
  CHECK(sites[2] == kMenu2);

  // A fourth way to open a book would go round the refusal.
  code.Put(0x500000, 0xe8, kOpenBookMenu);
  CHECK(!code.Find(sites));
  code.Put(0x500000, 0xe9, kOpenBookMenu);
  CHECK(!code.Find(sites));
  code.Wipe(0x500000);
  CHECK(code.Find(sites));

  // One is gone, or something else already replaced it.
  code.Wipe(kMenu2);
  CHECK(!code.Find(sites));
  // Three calls, but two of them in one function.
  code.Put(kMenu1 + 0x40, 0xe8, kOpenBookMenu);
  CHECK(!code.Find(sites));
  code.Wipe(kMenu1 + 0x40);
  // A jump is not a call that can be replaced.
  code.Put(kMenu2, 0xe9, kOpenBookMenu);
  CHECK(!code.Find(sites));

  // The last five bytes are read, and nothing past them.
  const std::vector<std::uint8_t> end{ 0xe8, 0xfb, 0xff, 0xff, 0xff, 0xe8 };
  CHECK(B::FindCallers(end.data(), end.size(), 0x1000, 0x1000).size() == 1);
  CHECK(B::FindCallers(end.data(), 4, 0x1000, 0x1000).empty());
}

struct Game
{
  B::Refusals refusals;
  int opened = 0;
  int named = 0;
  std::vector<B::Read> told;

  void Open(std::uint32_t bookId, std::uint32_t refId, const char* name)
  {
    B::OnOpen(
      refusals, bookId, refId,
      [&] {
        ++named;
        return std::string(name);
      },
      [&] { ++opened; }, [&](B::Read read) { told.push_back(read); });
  }
};

void TestOpens()
{
  constexpr std::uint32_t kWritten = 0x05000801;
  constexpr std::uint32_t kOther = 0x0001afd9;
  Game game;

  // Until the scripts take a record over, every book opens.
  game.Open(kWritten, 0, "A Life at Sea #12");
  CHECK(game.opened == 1 && game.told.empty());

  // Then that record stays shut, and the copy's name is told.
  game.refusals.Set(kWritten, true);
  game.Open(kWritten, 0, "A Life at Sea #12");
  CHECK(game.opened == 1);
  CHECK(game.told.size() == 1);
  CHECK(game.told.back().bookId == kWritten);
  CHECK(game.told.back().name == "A Life at Sea #12");
  CHECK(game.told.back().refId == 0);

  // Two copies of the one record are told apart.
  game.Open(kWritten, 0, "Letters Home #13");
  CHECK(game.told.size() == 2 && game.told.back().name == "Letters Home #13");

  // One lying in the world is refused too, and says which it is.
  game.Open(kWritten, 0xff000123, "A Life at Sea #12");
  CHECK(game.opened == 1);
  CHECK(game.told.size() == 3 && game.told.back().refId == 0xff000123);

  // Every other book opens as before, and is not even asked its name.
  const int named = game.named;
  game.Open(kOther, 0, "The Lusty Argonian Maid");
  game.Open(0, 0, "");
  CHECK(game.opened == 3 && game.told.size() == 3);
  CHECK(game.named == named);

  // A record given back opens again, and so does every one after a clear.
  game.refusals.Set(kWritten, false);
  game.Open(kWritten, 0, "A Life at Sea #12");
  CHECK(game.opened == 4);
  game.refusals.Set(kWritten, true);
  game.refusals.Clear();
  game.Open(kWritten, 0, "A Life at Sea #12");
  CHECK(game.opened == 5 && game.told.size() == 3);
}

int main()
{
  TestSites();
  TestOpens();
  if (!failed) {
    std::printf("BookMenuRefusal ok\n");
  }
  return failed ? 1 : 0;
}
