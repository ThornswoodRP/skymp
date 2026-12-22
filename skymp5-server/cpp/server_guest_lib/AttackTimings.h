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
  Thornswood's content build (scripts/dev/Build-AttackTimings.py), and the
  gamemode hands it over whole (ScampServer setAttackTimings). A project is
  the race's behaviour graph, as its record names it (RACE NAM3), with case
  ignored and / taken as \; an event is the attack's event, case ignored.

  The people's graph picks a different swing for each weapon in hand (its
  iRightHandType): a sword's attackStart runs 1.29 s with its blow at 0.37 s,
  a greatsword's 2 s with its blow at 0.8 s, fists' 1.08 s at 0.53 s. So each
  event has a row for each hand, named as kHands names them, or one row
  "any" when every hand plays it alike, as a creature's do. And the people's
  swings play at the weapon's speed (the clip's playbackSpeed is the graph's
  weaponSpeedMult): those rows say "speed": "weapon", and their seconds are
  at speed 1.
*/
struct AttackTiming
{
  // Seconds from the swing's start to when the attack is over and another
  // may start.
  float length = 0.f;
  // Seconds from the swing's start to each blow, in order, each within the
  // length.
  std::vector<float> hits;
  // Whether the clips play at the weapon's speed, so the seconds above are
  // at speed 1 and a weapon of speed 1.3 swings them in 1/1.3 of the time.
  bool atWeaponSpeed = false;
};

class AttackTimings
{
public:
  // The hands a row is named for, by WEAP animType (0 is fists, 9 the
  // crossbow); a row may also be "any".
  static constexpr const char* kHands[] = { "fists",     "sword", "dagger",
                                            "waraxe",    "mace",  "greatsword",
                                            "battleaxe", "bow",   "staff",
                                            "crossbow" };
  static constexpr const char* kAnyHand = "any";

  // {"<project>": {"<event>": {"<hand>": {"length": s, "hits": [s, ...],
  // "speed": "weapon" | "clip"}}}}. Throws on anything else, a hand kHands
  // does not name, a length that is not above zero, or a hit outside the
  // length or out of order, and then changes nothing.
  void Replace(const nlohmann::json& table);

  // The row for the hand (a kHands name), else the event's "any" row.
  const AttackTiming* Find(std::string_view project, std::string_view event,
                           std::string_view hand) const;

  bool Empty() const noexcept { return byProject.empty(); }

  static std::string Key(std::string_view text);

private:
  using Hands = std::unordered_map<std::string, AttackTiming>;
  std::unordered_map<std::string, std::unordered_map<std::string, Hands>>
    byProject;
};
