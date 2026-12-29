#pragma once
#include "FormDesc.h"
#include "NiPoint3.h"
#include "PartOne.h"
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

class MpActor;

namespace MovementValidation {
bool FinitePose(const NiPoint3& position, const NiPoint3& rotation);
bool Validate(PartOne& partOne, const NiPoint3& currentPos,
              const NiPoint3& currentRot, const FormDesc& currentCellOrWorld,
              const NiPoint3& newPos, const FormDesc& newCellOrWorld,
              Networking::UserId userId, MpActor* actor,
              const espm::LoadOrder& espmFiles,
              std::optional<uint32_t> teleportSeq = {});

// THORNSWOOD (Thornswood #8935). Whether a move of a character's own client
// is the game putting back a character that fell out of the world: the
// server's copy is under the world (its whole body below the lowest ground,
// WorldState::LowestGround) and the move ends in the same cell or
// worldspace, in the world again. Measured on Main on 13 Dec 2026 in
// Jorrvaskr (165b5): a character loaded under the floor fell to z -5000,
// below the cell's lowest walkable point (-3625), and the game set it down
// on the cell's center marker at -256,-776,64. The move is over 4096 units,
// so Validate refused it and sent the character back under the floor, 135
// times in 55 seconds. Where the game puts a fallen character is the game's
// own choice; the server judges only that it came back from under the world.
bool IsReturnFromUnderTheWorld(PartOne& partOne, const NiPoint3& currentPos,
                               const FormDesc& currentCellOrWorld,
                               const NiPoint3& newPos,
                               const FormDesc& newCellOrWorld,
                               const espm::LoadOrder& espmFiles);
}
