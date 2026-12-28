#include "MovementValidation.h"
#include "FormDesc.h"
#include "NiPoint3.h"
#include "PartOne.h"
#include "TeleportMessage2.h"
#include "UpdatePropertyMessage.h"
#include <nlohmann/json.hpp>
#include <cmath>
#include <string>

namespace MovementValidation {

bool FinitePose(const NiPoint3& position, const NiPoint3& rotation)
{
  return std::isfinite(position.x) && std::isfinite(position.y) &&
    std::isfinite(position.z) && std::isfinite(rotation.x) &&
    std::isfinite(rotation.y) && std::isfinite(rotation.z);
}

bool IsReturnFromUnderTheWorld(PartOne& partOne, const NiPoint3& currentPos,
                               const FormDesc& currentCellOrWorld,
                               const NiPoint3& newPos,
                               const FormDesc& newCellOrWorld,
                               const espm::LoadOrder& espmFiles)
{
  // About a person's height in units at scale 1: a whole body below the
  // ground is under the world, while feet a little under a floor's
  // walkable point are not.
  constexpr float kBody = 128.f;

  if (!FinitePose(currentPos, {}) || !FinitePose(newPos, {}) ||
      currentCellOrWorld != newCellOrWorld) {
    return false;
  }
  const uint32_t place = newCellOrWorld.ToFormId(espmFiles);
  const auto groundHere = partOne.worldState.LowestGround(place, currentPos);
  const auto groundThere = partOne.worldState.LowestGround(place, newPos);
  return groundHere && groundThere && currentPos.z + kBody < *groundHere &&
    newPos.z + kBody >= *groundThere;
}

bool Validate(PartOne& partOne, const NiPoint3& currentPos,
              const NiPoint3& currentRot, const FormDesc& currentCellOrWorld,
              const NiPoint3& newPos, const FormDesc& newCellOrWorld,
              Networking::UserId userId, MpActor* actor,
              const espm::LoadOrder& espmFiles,
              std::optional<uint32_t> teleportSeq)
{
  constexpr float kSqrMaxDistance = 4096.f * 4096.f;

  PartOneSendTargetWrapper& sendTarget = partOne.GetSendTarget();

  if (!FinitePose(newPos, {}) || currentCellOrWorld != newCellOrWorld ||
      (currentPos - newPos).SqrLength() >= kSqrMaxDistance) {

    // Not doing this to any NPCs at this moment, yet we might consider to
    bool isMe = actor && partOne.serverState.ActorByUser(userId) == actor;
    // THORNSWOOD (Thornswood #8935). The game's own move of a character
    // that fell out of the world is where the character is; sending it back
    // under the world is what left it in the void.
    if (isMe &&
        IsReturnFromUnderTheWorld(partOne, currentPos, currentCellOrWorld,
                                  newPos, newCellOrWorld, espmFiles)) {
      // #8899. Only the server knows this long move was accepted. Release
      // the matching arrival check without moving the character a second time.
      if (teleportSeq && *teleportSeq) {
        UpdatePropertyMessage receipt;
        receipt.idx = actor->GetIdx();
        receipt.refrId = actor->GetFormId();
        receipt.propName = "recoveredTeleport";
        receipt.dataDump = std::to_string(*teleportSeq);
        sendTarget.Send(userId, receipt, true);
      }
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
