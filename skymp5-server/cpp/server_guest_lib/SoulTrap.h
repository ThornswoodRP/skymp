#pragma once
#include <cstdint>
#include <optional>
#include <vector>

#include "Inventory.h"

class MpActor;
class WorldState;

// THORNSWOOD (Thornswood #9919). Actor.TrapSoul: the soul of somebody dead
// goes into an empty soul gem in the trapper's pack. The Soul Trap spells'
// effect script asks for it once its target has died under it.
//
// The soul's size is by the dead one's level, from the game's own settings
// (iLesserSoulActorLevel and the three above it). An NPC of a people
// (ActorTypeNPC) has a grand one that only a gem marked for it holds, a
// black soul gem. A person of ours is never trapped: that is a death their
// own story decides, not a way to fill a gem.
namespace SoulTrap {

struct Soul
{
  uint8_t size = 0; // 1 petty to 5 grand
  bool ofPeople = false;
};

std::optional<Soul> SoulOf(const MpActor& victim);

// The entry the soul goes into: an empty gem that can hold it, the smallest
// such, and one that is not for the souls of people before one that is.
std::optional<Inventory::Entry> PickGem(WorldState& worldState,
                                        const Inventory& pack,
                                        const Soul& soul);

// True: a gem in the trapper's pack was filled.
bool Trap(MpActor& trapper, MpActor& victim);

}
