#pragma once
#include "BookMenuRefusal.h"
#include <cstddef>
#include <cstdint>
#include <vector>

/*
  THORNSWOOD (Thornswood #4618). READING A SPELL TOME ASKS THE SERVER FIRST.

  The game taught the spell and took the tome out of the pack the moment it
  was read, and the server heard of it afterwards. A tome the server refused
  was already gone from the reader's screen, so the gamemode sent the whole
  pack back, twice.

  Every read goes through TESObjectBOOK::Read (Address Library id 17842),
  which answers whether the book was used up. For a spell tome it calls
  Actor::AddSpell (38716), and who called Read takes one book away when the
  answer is yes. A tome whose spell the reader knows already is answered with
  no, and stays. So a read that is answered with no, without being run,
  teaches nothing and takes nothing.

  Skill books and ordinary books go through the same function, so only a book
  that teaches a spell is kept from it, and only when the reader is the
  character of this game.

  What is known of the function is other people's published reading: the id is
  CommonLibSSE's, and the plugins Don't Eat Spell Tomes and Heart of Magic
  both work at the call of AddSpell, 0x11d bytes in. It was not read from the
  game here, so the install looks for that call, and for who calls Read, and
  replaces nothing when either is not as expected.

  This header holds what the native install and its test both use.
*/
namespace TomeRead {
constexpr std::uint32_t kReadId = 17842;
constexpr std::uint32_t kNextId = 17843;
constexpr std::uint32_t kAddSpellId = 38716;

// Where Read loads this game's own character and calls AddSpell on it.
constexpr std::size_t kTeachOffset = 0x11d;

// More callers than this and what was found is not what we think it is.
constexpr std::size_t kMaxCallers = 16;

// Whether the `size` bytes at `address` are the Read we know: mov rcx, [rip +
// x] and a call of AddSpell at its place, and no other call of it.
inline bool IsRead(const std::uint8_t* code, std::size_t size,
                   std::uintptr_t address, std::uintptr_t addSpell)
{
  constexpr std::size_t kCall = kTeachOffset + 7;
  if (size < kCall + 5 || code[kTeachOffset] != 0x48 ||
      code[kTeachOffset + 1] != 0x8b || code[kTeachOffset + 2] != 0x0d ||
      code[kCall] != 0xe8) {
    return false;
  }
  const auto calls =
    BookMenuRefusal::FindCallers(code, size, address, addSpell);
  return calls.size() == 1 && calls[0] == address + kCall;
}

// The calls of Read to replace. False when there are none, too many, or one
// is a jump, which cannot be replaced by a call.
inline bool FindSites(const std::uint8_t* code, std::size_t size,
                      std::uintptr_t address, std::uintptr_t read,
                      std::vector<std::uintptr_t>& sites)
{
  sites = BookMenuRefusal::FindCallers(code, size, address, read);
  if (sites.empty() || sites.size() > kMaxCallers) {
    return false;
  }
  for (const auto site : sites) {
    if (code[site - address] != 0xe8) {
      return false;
    }
  }
  return true;
}

struct Book
{
  std::uint32_t id = 0;
  bool teachesSpell = false;
};

// Somebody reads `book`. Answers whether it was used up. `read` is the game's
// own read. `ask` gets the id of a spell tome read while the scripts ask the
// server about them, and the game does nothing for it.
template <class ReadBook, class Ask>
bool OnRead(bool asked, bool ownCharacter, const Book& book, ReadBook read,
            Ask ask)
{
  if (!asked || !ownCharacter || !book.id || !book.teachesSpell) {
    return read();
  }
  ask(book.id);
  return false;
}
}
