#pragma once

#include <cstdint>
#include <vector>

class MpActor;
class WorldState;
class Inventory;
class NiPoint3;

namespace HeavyArmourSwimming {
bool IsDeepWaterForUntrained(MpActor& actor, uint32_t cellOrWorld,
                            const NiPoint3& pos);
std::vector<uint32_t> UnwearHeavyArmour(WorldState& world, Inventory& equipment);
void Reconcile(MpActor& actor, uint32_t cellOrWorld, const NiPoint3& pos);
void Notify(MpActor& actor);
}
