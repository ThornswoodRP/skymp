#pragma once
#include "libespm/Destruction.h"
#include "libespm/Loader.h"
#include <cstdint>
#include <optional>

// THORNSWOOD (Thornswood #8582). Skyrim's destruction stages, kept by the
// server. A destructible base record (DEST) has a health and stages, each
// entered once the reference's health falls to its share of that health. A
// stage may set off an explosion, disable the reference, mark it destroyed,
// keep damaging it by itself (an oil pool burning down) and refuse damage
// from outside. Scripts see the stage through GetCurrentDestructionStage and
// OnDestructionStageChanged: a hanging oil lamp falls and an oil pool burns
// by them (TrapOilPool places its explosion at stage 2 and goes out at 3).
//
// The server owns the damage a reference has taken (MpChangeForm's
// destructionDamage) and so its stage; every client is told the stage and
// shows it with the game's own destruction (MpObjectReference::DamageObject).
namespace Destruction {

enum class DamageKind
{
  // A hit or an explosion. A stage flagged IgnoreExternalDamage refuses it
  // while the reference is in it or is the next one to enter.
  External,
  // A script's DamageObject.
  Script,
  // The current stage's own damage per second.
  Self
};

struct Rules
{
  espm::DestructionData data;
  // The base record, for its form ids (explosions, debris).
  espm::LookupResult base;
};

// The destruction data of a reference's base, or nothing when it has none.
std::optional<Rules> RulesFor(const espm::Loader& loader, uint32_t baseId);

// The stage a reference with this much damage is in, as Papyrus numbers it:
// 0 while undamaged, then the DSTD index plus one.
int StageFor(const espm::DestructionData& data, float damage);

// The stage's own record, or nullptr for stage 0.
const espm::DestructionStage* StageData(const espm::DestructionData& data,
                                        int stage);

// Whether a reference in this stage takes damage from a hit or an explosion:
// neither the stage nor the next one ignores damage from outside.
bool TakesExternalDamage(const espm::DestructionData& data, int stage);

// The least damage that puts the reference in this stage (0 for stage 0).
float DamageToReach(const espm::DestructionData& data, int stage);

}
