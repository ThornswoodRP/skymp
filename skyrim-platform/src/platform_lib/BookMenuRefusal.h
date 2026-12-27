#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

/*
  THORNSWOOD (Thornswood #8872). THE GAME DOES NOT OPEN A BOOK RECORD THE
  SCRIPTS TOOK OVER, AND THE SCRIPTS HEAR WHICH COPY WAS READ.

  Every book people write is one book record, carried under a name the server
  issued (Thornswood #4566). Its words are the server's, so only
  openBookWithText may open it. The game opened it as well, with the record's
  own words, and nothing could stop that: bookRead comes once the book is
  open, and names the record and not the copy.

  The game opens every book with BookMenu::OpenBookMenu (Address Library id
  51053), which it calls from three places in 1.6.1170: one for a book lying
  in the world (in 17840) and two for a book read in a menu (in 51149 and
  51870), which pass no reference. TESObjectBOOK::Activate is not on the way
  of a book read from the pack. The places are the tes4skyrim project's
  published reading of the game (docs/commentary/morrowind_runtime.md there).

  Those three calls go to a function of ours. It refuses the records the
  scripts named and hands every other book on as it came. openBookWithText
  calls OpenBookMenu itself, so it is never refused.

  Since the calls were not read from the game here, the install looks for
  them: the game's code must hold exactly three calls of OpenBookMenu, one in
  each of those functions. Anything else, and nothing is replaced.

  This header holds what the native install and its test both use.
*/
namespace BookMenuRefusal {
constexpr std::uint32_t kOpenBookMenuId = 51053;

// The functions that open a book. Each ends where the next id begins.
struct Opener
{
  std::uint32_t id;
  std::uint32_t nextId;
};
constexpr std::array<Opener, 3> kOpeners{ {
  { 17840, 17841 }, // a book in the world
  { 51149, 51150 }, // a book in a menu
  { 51870, 51871 }, // a book in a menu
} };

struct Range
{
  std::uintptr_t begin;
  std::uintptr_t end;
};
using Ranges = std::array<Range, kOpeners.size()>;
using Sites = std::array<std::uintptr_t, kOpeners.size()>;

// Every place in `size` bytes of code, which stand at `address`, that calls
// or jumps to `target` by a 32 bit offset.
inline std::vector<std::uintptr_t> FindCallers(const std::uint8_t* code,
                                               std::size_t size,
                                               std::uintptr_t address,
                                               std::uintptr_t target)
{
  std::vector<std::uintptr_t> found;
  for (std::size_t i = 0; i + 5 <= size; ++i) {
    if (code[i] != 0xe8 && code[i] != 0xe9) {
      continue;
    }
    std::int32_t rel = 0;
    std::memcpy(&rel, code + i + 1, sizeof(rel));
    if (address + i + 5 + static_cast<std::intptr_t>(rel) == target) {
      found.push_back(address + i);
    }
  }
  return found;
}

// The calls to replace, one for each opener. False when the game's callers
// are not one call in each opener and no other.
inline bool FindSites(const std::uint8_t* code, std::size_t size,
                      std::uintptr_t address, std::uintptr_t target,
                      const Ranges& openers, Sites& sites)
{
  const auto callers = FindCallers(code, size, address, target);
  if (callers.size() != openers.size()) {
    return false;
  }
  for (std::size_t i = 0; i < openers.size(); ++i) {
    std::size_t inside = 0;
    for (const auto caller : callers) {
      if (caller >= openers[i].begin && caller < openers[i].end &&
          code[caller - address] == 0xe8) {
        sites[i] = caller;
        ++inside;
      }
    }
    if (inside != 1) {
      return false;
    }
  }
  return true;
}

struct Read
{
  std::uint32_t bookId = 0;
  std::uint32_t refId = 0; // 0 for a book read in a menu
  std::string name;        // empty for a copy with no name of its own
};

// The records the scripts took over. The script thread names them and the
// game opens books on its own.
class Refusals
{
public:
  void Set(std::uint32_t bookId, bool refused)
  {
    std::lock_guard l(m);
    if (refused) {
      books.insert(bookId);
    } else {
      books.erase(bookId);
    }
  }

  void Clear()
  {
    std::lock_guard l(m);
    books.clear();
  }

  bool Has(std::uint32_t bookId) const
  {
    std::lock_guard l(m);
    return books.count(bookId) != 0;
  }

private:
  mutable std::mutex m;
  std::unordered_set<std::uint32_t> books;
};

// The game is about to open `bookId`. Either `open` runs, which is the game's
// own open, or `tell` gets the read that was refused. `nameOf` is asked only
// for a refused one.
template <class NameOf, class Open, class Tell>
void OnOpen(const Refusals& refusals, std::uint32_t bookId,
            std::uint32_t refId, NameOf nameOf, Open open, Tell tell)
{
  if (!bookId || !refusals.Has(bookId)) {
    open();
    return;
  }
  Read read;
  read.bookId = bookId;
  read.refId = refId;
  read.name = nameOf();
  tell(std::move(read));
}
}
