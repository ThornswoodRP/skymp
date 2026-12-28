#pragma once
#include <atomic>
#include <cstdint>
#include <mutex>
#include <set>

/*
  THORNSWOOD PATCH. Characters whose spells make no sound (Thornswood #9823,
  Quiet Casting).

  A spell's own sounds (drawn, charging, ready, let go, held) are made ready
  by the caster in ActorMagicCaster::PrepareSound, from the list the spell's
  effect carries, and the game plays only what was made ready there. For a
  character on this list the hook in QuietCastingHook.cpp makes none ready, so
  there is nothing to play. What the spell's projectile does in the air and
  where it lands belongs to the projectile, and is still heard.

  Which characters are on it is skymp5-client's to say, from the server's
  "castsQuietly".

  Nothing here knows the game, which is what lets unit\platform_lib_tests
  test it.
*/
class QuietCasters
{
public:
  static QuietCasters& GetSingleton();

  // quiet=false takes the form off the list.
  void Set(uint32_t formId, bool quiet);

  bool Has(uint32_t formId) const;

  size_t Size() const;

private:
  mutable std::mutex m;
  std::set<uint32_t> formIds;
  // Read without the lock for every sound of every caster, so an empty list
  // costs the hook no lock at all.
  std::atomic<size_t> count{ 0 };
};
