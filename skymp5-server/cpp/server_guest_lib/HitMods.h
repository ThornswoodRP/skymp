#pragma once
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

class MpActor;

/*
  THORNSWOOD PATCH (Thornswood #9823). WHAT THE SKILL TREE'S PERKS DO TO A
  HIT THE SERVER WORKS OUT.

  The server works out every hit (TES5DamageFormula), so a perk that changes
  a hit has to be counted there. The gamemode owns the tree, its numbers and
  which perks are held, and writes what they come to on each character as
  the hitMods property, an object of these names to numbers. The engine owns
  when each one applies, because that is a question about the hit:

    sneakAttackMult        every sneak attack this actor deals is multiplied
                           by it (Backstab, a tenth more a point)
    daggerSneakAttackMult  and one with a dagger by this as well (Assassin)
    heavySetIncomingMult   what lands on this actor is multiplied by it while
                           it wears a cuirass and every armour piece it wears
                           is heavy (Juggernaut)
    blockStopsShots        not 0: an arrow or bolt this actor blocks lands
                           nothing (Shield Wall)
    afterBlockMult         this actor's next blow within afterBlockSeconds of
                           a hit it blocked is multiplied by it (Riposte)
    afterBlockSeconds
    swordCriticalChance    percent added to the chance of a critical hit with
                           a sword or a greatsword
    bluntArmourMult        how much of the target's armour counts against a
                           mace or a warhammer (0.75: a quarter is ignored)
    bowArmourMult          and against an arrow or a bolt (Lethal Aim)
    mountedMult            every weapon blow this actor deals while it rides
                           a horse it holds (MountAuthority) is multiplied by
                           it (Mounted, a twentieth more a point). PartOne
                           applies it, because the horse is PartOne's
    fullDrawMult           a shot from a bow this actor drew all the way, or
                           from a crossbow, is multiplied by it (Deadeye)
    powerSweepAngle        a power attack of this actor with a two-handed
                           weapon that lands on somebody lands on everybody
                           else within its reach and this many degrees to
                           either side of where it faces (Cleave;
                           ActionListener::SweepBlow)
    dualWieldSpeedMult     how many times faster this actor may strike while
                           each hand holds a weapon (Dual wield, a twentieth
                           more a point). Its own game plays the swings that
                           fast; this moves the pace the server holds them to
    armourSpellAdd         armour points added to every Alteration spell this
                           actor casts that gives armour, on whomever it
                           lands (Stoneskin; SpellValues::Land)

  And one that is about a pocket and not a hit, kept here because it is the
  same thing, a perk the engine has to know about:

    pickpocketWornJewellery  not 0: this actor may pickpocket a ring or a
                           necklace somebody is wearing (Light Fingers;
                           MpActor::MayTakeWorn)

  A name not in this list, a number that is not finite and one under 0 are
  refused with a throw that names them, and the actor keeps what it had. In
  memory only, like valueAdds: the gamemode writes it for each character it
  puts in the world.
*/
namespace HitMods {

inline constexpr std::string_view kSneakAttackMult = "sneakAttackMult";
inline constexpr std::string_view kDaggerSneakAttackMult =
  "daggerSneakAttackMult";
inline constexpr std::string_view kHeavySetIncomingMult =
  "heavySetIncomingMult";
inline constexpr std::string_view kBlockStopsShots = "blockStopsShots";
inline constexpr std::string_view kAfterBlockMult = "afterBlockMult";
inline constexpr std::string_view kAfterBlockSeconds = "afterBlockSeconds";
inline constexpr std::string_view kSwordCriticalChance =
  "swordCriticalChance";
inline constexpr std::string_view kBluntArmourMult = "bluntArmourMult";
inline constexpr std::string_view kBowArmourMult = "bowArmourMult";
inline constexpr std::string_view kMountedMult = "mountedMult";
inline constexpr std::string_view kFullDrawMult = "fullDrawMult";
inline constexpr std::string_view kPowerSweepAngle = "powerSweepAngle";
inline constexpr std::string_view kDualWieldSpeedMult = "dualWieldSpeedMult";
inline constexpr std::string_view kArmourSpellAdd = "armourSpellAdd";
inline constexpr std::string_view kPickpocketWornJewellery =
  "pickpocketWornJewellery";

// The property's names, as above.
const std::vector<std::string_view>& Names();

// The mods by name, as the hitMods property is written. Throws on a name
// not in Names(), a number that is not finite or one under 0.
std::map<std::string, float> FromNames(
  const std::vector<std::pair<std::string, double>>& named);

// The actor's mod by name, or otherwise when the gamemode wrote none.
float Of(const MpActor& actor, std::string_view name, float otherwise);
}
