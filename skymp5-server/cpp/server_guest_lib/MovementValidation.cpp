#include "MovementValidation.h"
#include "FormDesc.h"
#include "LocationalDataUtils.h"
#include "NiPoint3.h"
#include "PartOne.h"
#include "TeleportMessage2.h"
#include "libespm/CELL.h"
#include "libespm/Convert.h"
#include "libespm/REFR.h"
#include "libespm/Utils.h"
#include <algorithm>
#include <cmath>
#include <nlohmann/json.hpp>
#include <string>
#include <utility>
#include <vector>

namespace MovementValidation {

bool IsInteriorFallRescue(PartOne& partOne, const NiPoint3& currentPos,
                          const FormDesc& currentCellOrWorld,
                          const NiPoint3& newPos,
                          const FormDesc& newCellOrWorld,
                          const espm::LoadOrder& espmFiles)
{
  // Skyrim.esm's COCMarkerHeading, the marker a cell is entered at when no
  // door names a place.
  constexpr uint32_t kCocMarkerHeading = 0x32;
  // The platform log gives the game's place in whole units, 0.3 units from
  // the marker in Jorrvaskr. 16 units holds the check to the marker: every
  // other spot in the cell is still refused.
  constexpr float kOnMarker = 16.f;

  if (currentCellOrWorld != newCellOrWorld || newPos.z <= currentPos.z ||
      !partOne.worldState.HasEspm()) {
    return false;
  }
  const auto& br = partOne.worldState.GetEspm().GetBrowser();
  const uint32_t cellId = newCellOrWorld.ToFormId(espmFiles);
  const auto cell = br.LookupById(cellId);
  if (!cell.rec || !(cell.rec->GetType() == espm::CELL::kType)) {
    return false;
  }

  auto& cache = partOne.worldState.GetEspmCache();
  // The browser files a reference under its cell and the 4096-unit square
  // its own position falls in, cut toward zero as here. A marker beside
  // the move can be in the next square.
  const auto square = [](float v) { return static_cast<int16_t>(v / 4096); };
  std::vector<std::pair<int16_t, int16_t>> squares;
  for (float dx : { -kOnMarker, kOnMarker }) {
    for (float dy : { -kOnMarker, kOnMarker }) {
      std::pair<int16_t, int16_t> at{ square(newPos.x + dx),
                                      square(newPos.y + dy) };
      if (std::find(squares.begin(), squares.end(), at) == squares.end()) {
        squares.push_back(at);
      }
    }
  }

  for (size_t i = 0;; ++i) {
    const auto combMapping = br.GetCombMapping(i);
    const auto rawMapping = br.GetRawMapping(i);
    if (!combMapping || !rawMapping) {
      break;
    }
    const uint32_t fileCellId = espm::utils::GetMappedId(cellId, *rawMapping);
    for (const auto& [x, y] : squares) {
      for (auto rec : *br.GetRecordsAtPos(fileCellId, x, y)[i]) {
        const uint32_t refId =
          espm::utils::GetMappedId(rec->GetId(), *combMapping);
        // The reference as the last plugin that edits it leaves it.
        const auto winner = br.LookupById(refId);
        const auto refr = espm::Convert<espm::REFR>(winner.rec);
        if (!refr) {
          continue;
        }
        const auto data = refr->GetData(cache);
        if (!data.loc || winner.ToGlobalId(data.baseId) != kCocMarkerHeading ||
            LocationalDataUtils::GetWorldOrCell(br, winner) != cellId) {
          continue;
        }
        const NiPoint3& marker = LocationalDataUtils::GetPos(data.loc);
        if ((marker - newPos).SqrLength() <= kOnMarker * kOnMarker) {
          return true;
        }
      }
    }
  }
  return false;
}

bool Validate(PartOne& partOne, const NiPoint3& currentPos,
              const NiPoint3& currentRot, const FormDesc& currentCellOrWorld,
              const NiPoint3& newPos, const FormDesc& newCellOrWorld,
              Networking::UserId userId, MpActor* actor,
              const espm::LoadOrder& espmFiles)
{
  constexpr float kSqrMaxDistance = 4096.f * 4096.f;

  PartOneSendTargetWrapper& sendTarget = partOne.GetSendTarget();

  if (currentCellOrWorld != newCellOrWorld ||
      (currentPos - newPos).SqrLength() >= kSqrMaxDistance) {

    // Not doing this to any NPCs at this moment, yet we might consider to
    bool isMe = actor && partOne.serverState.ActorByUser(userId) == actor;
    // THORNSWOOD (Thornswood #8935). The game's own move of a character
    // that fell out of the cell is where the character is; sending it back
    // under the floor is what left it in the void.
    if (isMe &&
        IsInteriorFallRescue(partOne, currentPos, currentCellOrWorld, newPos,
                             newCellOrWorld, espmFiles)) {
      return true;
    }
    if (isMe) {
      TeleportMessage2 msg;
      msg.pos = { currentPos[0], currentPos[1], currentPos[2] };
      msg.rot = { currentRot[0], currentRot[1], currentRot[2] };
      msg.worldOrCell = currentCellOrWorld.ToFormId(espmFiles);
      // THORNSWOOD. Numbered, so that packets the client sends before it
      // carries this out are recognised and not answered again (see
      // ActionListener::OnUpdateMovement).
      msg.teleportSeq = actor->NumberTeleportForOwnClient();
      sendTarget.Send(userId, msg, true);
    }
    return false;
  }
  return true;
}

} // namespace MovementValidation
