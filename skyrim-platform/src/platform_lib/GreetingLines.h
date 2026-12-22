#pragma once
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <unordered_map>
#include <vector>

/*
  THORNSWOOD (Thornswood #9537). AN NPC SAYS EACH HELLO ONCE PER APPROACH.

  What a tester reported from Main on 18 Dec 2026: carriage drivers keep
  saying the same line while somebody stands near them.

  An NPC's hello is started by the game itself, on each person's own machine.
  Read from SkyrimSE.exe 1.6.1170: Address Library id 39632 runs on every AI
  update of an NPC. While the local character is within
  fAIMinGreetingDistance (150 units) and the greeting timer (high process
  data +0x314) has run out, it calls 37367(actor, no line). 37367 asks 19519
  for a line, says it, and sets the timer to fAIGreetingTimer (5 seconds).
  Nothing there knows that this person has been greeted already, so a new
  hello starts 5 seconds after the last one for as long as they stay.

  What kept that from showing in Skyrim is each line's own rest ("hours until
  reset" on the INFO record), counted in game hours. A driver has three lines
  of his own that rest for half a game hour, and behind them the lines any
  commoner has, which don't rest at all. Skyrim's clock runs 20 times faster
  than real time, so his own lines came back after 90 seconds. Ours keeps
  real time, so they rest for 30 real minutes, and he is left repeating the
  lines without a rest.

  So the check remembers what each NPC has said since the person came up to
  them. 39632's call to 37367 goes to a function that asks 19519 for the line
  as 37367 would, and says it only when the NPC has not said it on this
  approach. A line already said starts nothing and sets the same timer, so
  the next pick comes 5 seconds later, as after a hello. An NPC with more
  lines goes on to the others and then falls silent. When the person walks
  off, the NPC may say them all again.

  Only this call is changed. A hello that opens a conversation, one a script
  or a scene asks for, and remarks about what somebody does (a drawn bow, a
  shout) come from other callers and are as they were.

  This header holds what the native install and its test both use.
*/
namespace GreetingLines {
constexpr std::uint32_t kCheckId = 39632;  // AIProcess: greet somebody near
constexpr std::uint32_t kSayId = 37367;    // Actor: say a hello (line or none)
constexpr std::uint32_t kPickId = 19519;   // Actor: pick a hello
constexpr std::uint32_t kIsGreetingId = 39353;  // AIProcess: a hello is on
constexpr std::uint32_t kSetTimerId = 39413;    // AIProcess: greeting timer
constexpr std::uint32_t kTimerSettingId = 370897;     // fAIGreetingTimer
constexpr std::uint32_t kDistanceSettingId = 370892;  // fAIMinGreetingDistance

// In 1.6.1170, for the test.
constexpr std::uintptr_t kCheckRva = 0x6f16d0;
constexpr std::uintptr_t kSayRva = 0x66b410;

constexpr std::size_t kSiteOffset = 0x2b8;  // in 39632
constexpr std::array<std::uint8_t, 15> kSite{
  0x33, 0xd2,                    // xor edx,edx        no line
  0x48, 0x8b, 0xcf,              // mov rcx,rdi        the actor
  0xe8, 0x7e, 0x9a, 0xf7, 0xff,  // call 37367         <- the call replaced
  0xe9, 0xdf, 0x00, 0x00, 0x00   // jmp 39632+0x3a6    its result is not used
};
constexpr std::size_t kCallOffset = kSiteOffset + 5;

inline bool Matches(const std::uint8_t* check)
{
  return std::memcmp(check + kSiteOffset, kSite.data(), kSite.size()) == 0;
}

// What each NPC has said to the local character since they came near. NPCs
// are kept by handle, so a later actor with the same form id is another one.
// The AI may run on more than one thread.
class Said
{
public:
  bool Has(std::uint32_t actor, std::uint32_t line) const
  {
    std::lock_guard l(m);
    const auto it = lines.find(actor);
    return it != lines.end() &&
      std::find(it->second.begin(), it->second.end(), line) !=
      it->second.end();
  }

  void Add(std::uint32_t actor, std::uint32_t line)
  {
    std::lock_guard l(m);
    lines[actor].push_back(line);
  }

  void Forget(std::uint32_t actor)
  {
    std::lock_guard l(m);
    lines.erase(actor);
  }

  std::vector<std::uint32_t> Actors() const
  {
    std::lock_guard l(m);
    std::vector<std::uint32_t> res;
    res.reserve(lines.size());
    for (const auto& [actor, _] : lines) {
      res.push_back(actor);
    }
    return res;
  }

private:
  mutable std::mutex m;
  std::unordered_map<std::uint32_t, std::vector<std::uint32_t>> lines;
};

// One hello the game wants to start. pick() returns the line's form id, 0 for
// none; say() says it and returns whether it started; rest() sets the
// greeting timer. False when the NPC had said the line on this approach.
template <class Pick, class Say, class Rest>
bool Hello(Said& said, std::uint32_t actor, Pick pick, Say say, Rest rest)
{
  const std::uint32_t line = pick();
  if (!line) {
    return true;
  }
  if (said.Has(actor, line)) {
    rest();
    return false;
  }
  if (say()) {
    said.Add(actor, line);
  }
  return true;
}

// An approach is over when the person is somewhere else, or twice as far off
// as the distance a hello starts at. Twice, so that standing at the edge of
// that distance and shifting about is not a new approach each time.
inline bool ApproachOver(bool samePlace, float distance,
                         float greetingDistance)
{
  return !samePlace || distance > 2 * greetingDistance;
}
}
