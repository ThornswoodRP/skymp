#pragma once
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include <nlohmann/json_fwd.hpp>

/*
  THORNSWOOD (Thornswood #8986, #9000, #9553). How long each attack the game
  plays runs, and when in it each blow lands, by behaviour project and attack
  event.

  Until 22 Dec 2026 a server NPC swung again as soon as the weapon speed
  floor (CanHit) allowed, 0.77 s for a bite, and its blow landed the moment
  the swing started. Every game plays the swing as a clip its race's
  behaviour graph picks for the event: a frostbite spider's
  attackStart_Bite1 plays Attack_BiteHigh, 1.17 s long, its HitFrame at
  0.63 s. So a spider bit about half again as often as the bites anybody
  saw, each before it was shown (measured on the box from Skyrim -
  Animations.bsa, Thornswood's scripts/dev/List-AttackAnimations.py).

  The table is read out of the game's behaviour graphs and animation data by
  Thornswood's content build, and the gamemode hands it over whole
  (ScampServer setAttackTimings). A project is the race's behaviour graph,
  as its record names it (RACE NAM3), with case ignored and / taken as \;
  an event is the attack's event, case ignored.
*/
struct AttackTiming
{
  // Seconds from the swing's start to when the attack is over and another
  // may start.
  float length = 0.f;
  // Seconds from the swing's start to each blow, in order, each within the
  // length.
  std::vector<float> hits;
};

class AttackTimings
{
public:
  // {"<project>": {"<event>": {"length": s, "hits": [s, ...]}}}. Throws on
  // anything else, a length that is not above zero, or a hit outside the
  // length or out of order, and then changes nothing.
  void Replace(const nlohmann::json& table);

  const AttackTiming* Find(std::string_view project,
                           std::string_view event) const;

  bool Empty() const noexcept { return byProject.empty(); }

  static std::string Key(std::string_view text);

private:
  std::unordered_map<std::string,
                     std::unordered_map<std::string, AttackTiming>>
    byProject;
};
