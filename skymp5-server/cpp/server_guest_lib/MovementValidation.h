#pragma once
#include "FormDesc.h"
#include "NiPoint3.h"
#include "PartOne.h"
#include <cstdint>
#include <string>
#include <vector>

class MpActor;

namespace MovementValidation {
bool Validate(PartOne& partOne, const NiPoint3& currentPos,
              const NiPoint3& currentRot, const FormDesc& currentCellOrWorld,
              const NiPoint3& newPos, const FormDesc& newCellOrWorld,
              Networking::UserId userId, MpActor* actor,
              const espm::LoadOrder& espmFiles);

// THORNSWOOD (Thornswood #8935). Whether a move of a character's own client
// is the game putting a character that fell out of an interior cell back on
// the cell's center marker (COCMarkerHeading): from below, inside the same
// cell, onto that marker. Measured on Main on 13 Dec 2026 in Jorrvaskr
// (165b5): a character loaded under the floor fell to z -5000 and the game
// set it down at -256,-776,64, the cell's COCMarkerHeading reference 17217
// at -256.2,-776.2,64.0. The move is over 4096 units, so Validate refused it
// and sent the character back under the floor, 135 times in 55 seconds.
bool IsInteriorFallRescue(PartOne& partOne, const NiPoint3& currentPos,
                          const FormDesc& currentCellOrWorld,
                          const NiPoint3& newPos,
                          const FormDesc& newCellOrWorld,
                          const espm::LoadOrder& espmFiles);
}
