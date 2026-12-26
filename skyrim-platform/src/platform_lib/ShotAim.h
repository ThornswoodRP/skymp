#pragma once
#include <array>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <unordered_map>

/*
  THORNSWOOD (Thornswood #10192). A SERVER NPC'S ARROW FLIES AT WHOEVER THE
  SERVER SAYS IT IS SHOT AT.

  What a tester saw on Dev on 23 Dec 2026: enemy archers never shoot. The
  server had no ranged attack for them. It has one now, and every game plays
  it on its own copy of the archer: the bow is drawn and let go by the
  archer's own animation events, and the game's own arrow leaves the bow. The
  copy has to know where to aim, and it can't: a copy the server runs thinks
  nothing for itself.

  Read from SkyrimSE.exe 1.6.1170: TESObjectWEAP::Fire (Address Library id
  18102) aims an NPC's shot in one of two ways. It asks 38563 whether the
  shooter is in Skyrim's combat. If so the combat controller gives the aim
  (418638), and with no aim there no arrow leaves the bow at all. If not, it
  takes the target the shooter's AI process holds (39136 gives its handle)
  and aims at that target's body, with the arrow's speed, its fall and the
  target's movement counted in.

  The second way is the one wanted, with the target the server named. So
  those two calls go to functions of ours: for a shot the server aimed, the
  first answers "not in combat" and the second gives the server's target. For
  every other shot both do what they did.

  Nothing about the shooter or its AI is written, so nothing has to be put
  back after the shot. Each aim is for one shot: Fire takes it.

  This header holds what the native install and its test both use.
*/
namespace ShotAim {
constexpr std::uint32_t kFireId = 18102;       // TESObjectWEAP::Fire
constexpr std::uint32_t kInCombatId = 38563;   // Actor: in Skyrim's combat
constexpr std::uint32_t kGetTargetId = 39136;  // AIProcess: its target

// In 1.6.1170, for the test.
constexpr std::uintptr_t kFireRva = 0x286c90;
constexpr std::uintptr_t kInCombatRva = 0x6b6df0;
constexpr std::uintptr_t kGetTargetRva = 0x6d6b50;

constexpr std::size_t kInCombatSiteOffset = 0x44a; // in 18102
constexpr std::array<std::uint8_t, 16> kInCombatSite{
  0x49, 0x8b, 0xcd,                  // mov rcx,r13     the shooter
  0xe8, 0x0e, 0xfd, 0x42, 0x00,      // call 38563      <- replaced
  0x84, 0xc0,                        // test al,al
  0x0f, 0x84, 0xf6, 0x01, 0x00, 0x00 // je 18102+0x650  not in combat
};
constexpr std::size_t kInCombatCall = kInCombatSiteOffset + 3;

constexpr std::size_t kGetTargetSiteOffset = 0x659; // in 18102
constexpr std::array<std::uint8_t, 12> kGetTargetSite{
  0x48, 0x8d, 0x55, 0x2c,      // lea rdx,[rbp+2ch]   where the handle goes
  0x48, 0x8b, 0xcf,            // mov rcx,rdi         the shooter's process
  0xe8, 0x5b, 0xf8, 0x44, 0x00 // call 39136          <- replaced
};
constexpr std::size_t kGetTargetCall = kGetTargetSiteOffset + 7;

inline bool Matches(const std::uint8_t* fire)
{
  return std::memcmp(fire + kInCombatSiteOffset, kInCombatSite.data(),
                     kInCombatSite.size()) == 0 &&
    std::memcmp(fire + kGetTargetSiteOffset, kGetTargetSite.data(),
                kGetTargetSite.size()) == 0;
}

// Where a five byte call at `site` (an address or an rva) goes.
inline std::uintptr_t CallTarget(std::uintptr_t site,
                                 const std::uint8_t* bytes)
{
  std::int32_t rel = 0;
  std::memcpy(&rel, bytes + 1, sizeof(rel));
  return site + 5 + rel;
}

// The shots the server has aimed and the game has not fired yet: who each
// shooter's next one is for, by form id. The script thread names them and
// the game fires on its own threads.
class Aims
{
public:
  // A target of 0 takes the shooter's aim away.
  void Set(std::uint32_t shooter, std::uint32_t target)
  {
    std::lock_guard l(m);
    if (target) {
      targets[shooter] = target;
    } else {
      targets.erase(shooter);
    }
  }

  // The shooter's aim, which is then used up; 0 for none.
  std::uint32_t Take(std::uint32_t shooter)
  {
    std::lock_guard l(m);
    const auto it = targets.find(shooter);
    if (it == targets.end()) {
      return 0;
    }
    const auto target = it->second;
    targets.erase(it);
    return target;
  }

private:
  std::mutex m;
  std::unordered_map<std::uint32_t, std::uint32_t> targets;
};
}
