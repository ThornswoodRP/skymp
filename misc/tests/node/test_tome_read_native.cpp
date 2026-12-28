// Thornswood #4618: a spell tome is asked about before the game teaches its
// spell and takes it. See skyrim-platform/src/platform_lib/TomeRead.h.
//
// Lays the read and its callers out where 1.6.1170's functions stand, checks
// which layouts the install accepts, then what a read does. No game, DLL,
// user data or game assets are involved: the layouts are made here, so this
// does not show that the game's own code is laid out so. The install checks
// that in the game.
#include "TomeRead.h"
#include <cstdio>
#include <cstring>

namespace T = TomeRead;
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

// Where the read stands in 1.6.1170, from the Address Library. AddSpell and
// the callers only have to be elsewhere.
constexpr std::uintptr_t kText = 0x1000;
constexpr std::uintptr_t kTextEnd = 0x930000;
constexpr std::uintptr_t kRead = 0x27aad0;
constexpr std::uintptr_t kReadEnd = 0x27ad20;
constexpr std::uintptr_t kAddSpell = 0x6b0000;
constexpr std::uintptr_t kMenu = 0x92f7e7;
constexpr std::uintptr_t kWorld = 0x27a900;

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

  void Wipe(std::uintptr_t at, std::size_t size)
  {
    std::memset(&bytes[at - kText], 0xcc, size);
  }

  // mov rcx, [rip + x] and the call of AddSpell.
  void PutTeach()
  {
    const std::uint8_t load[] = { 0x48, 0x8b, 0x0d, 1, 2, 3, 4 };
    std::memcpy(&bytes[kRead + 0x11d - kText], load, sizeof(load));
    Put(kRead + 0x124, 0xe8, kAddSpell);
  }

  bool IsRead(std::size_t size = kReadEnd - kRead) const
  {
    return T::IsRead(&bytes[kRead - kText], size, kRead, kAddSpell);
  }

  bool Find(std::vector<std::uintptr_t>& sites) const
  {
    return T::FindSites(bytes.data(), bytes.size(), kText, kRead, sites);
  }
};

void TestCode()
{
  Code code;
  CHECK(!code.IsRead());
  code.PutTeach();
  CHECK(code.IsRead());

  // The call goes somewhere else: another version, or another mod's hook.
  code.Put(kRead + 0x124, 0xe8, kAddSpell + 0x10);
  CHECK(!code.IsRead());
  // It is there, but not where it is expected.
  code.Wipe(kRead + 0x11d, 12);
  code.Put(kRead + 0x80, 0xe8, kAddSpell);
  CHECK(!code.IsRead());
  // Twice is not the function we know.
  code.PutTeach();
  CHECK(!code.IsRead());
  code.Wipe(kRead + 0x80, 5);
  CHECK(code.IsRead());
  // What loads the character is something else.
  code.bytes[kRead + 0x11d - kText] = 0x90;
  CHECK(!code.IsRead());
  code.PutTeach();
  // A function that ends before the call is not read past its end.
  CHECK(!code.IsRead(0x128));
  CHECK(code.IsRead(0x129));
}

void TestCallers()
{
  Code code;
  std::vector<std::uintptr_t> sites;
  CHECK(!code.Find(sites) && sites.empty());

  code.Put(kWorld, 0xe8, kRead);
  code.Put(kMenu, 0xe8, kRead);
  // A call of the function after it is not a read.
  code.Put(0x500000, 0xe8, kReadEnd);
  CHECK(code.Find(sites));
  CHECK(sites.size() == 2 && sites[0] == kWorld && sites[1] == kMenu);

  // A jump cannot be replaced by a call, and a read left out would teach.
  code.Put(0x600000, 0xe9, kRead);
  CHECK(!code.Find(sites));
  CHECK(sites.size() == 3);
  code.Wipe(0x600000, 5);

  for (std::size_t i = 0; i < T::kMaxCallers; ++i) {
    code.Put(0x700000 + i * 0x10, 0xe8, kRead);
  }
  CHECK(!code.Find(sites));
}

// The game as it is: a spell tome it reads is learned and used up.
struct Game
{
  bool asked = false;
  int read = 0;
  int taught = 0;
  std::vector<std::uint32_t> requests;

  bool Read(bool ownCharacter, const T::Book& book)
  {
    return T::OnRead(
      asked, ownCharacter, book,
      [&] {
        ++read;
        taught += book.teachesSpell;
        return book.teachesSpell;
      },
      [&](std::uint32_t id) { requests.push_back(id); });
  }
};

void TestReads()
{
  const T::Book tome{ 0x9cd51, true };
  const T::Book book{ 0x1afd9, false };
  Game game;

  // Until the scripts ask, the game reads a tome itself.
  CHECK(game.Read(true, tome));
  CHECK(game.taught == 1 && game.requests.empty());

  // Then a read teaches nothing, takes nothing and is a request.
  game.asked = true;
  CHECK(!game.Read(true, tome));
  CHECK(game.taught == 1 && game.read == 1);
  CHECK(game.requests.size() == 1 && game.requests[0] == 0x9cd51);

  // Read again, asked again: the tome is still there.
  CHECK(!game.Read(true, tome));
  CHECK(game.requests.size() == 2 && game.taught == 1);

  // Every other book reads as before, and asks nothing.
  CHECK(!game.Read(true, book));
  CHECK(game.read == 2 && game.requests.size() == 2);
  // So does anything somebody else reads, and a read of nothing.
  CHECK(game.Read(false, tome));
  CHECK(!game.Read(true, T::Book{}));
  CHECK(game.read == 4 && game.requests.size() == 2);
}

int main()
{
  TestCode();
  TestCallers();
  TestReads();
  if (!failed) {
    std::printf("TomeRead ok\n");
  }
  return failed ? 1 : 0;
}
