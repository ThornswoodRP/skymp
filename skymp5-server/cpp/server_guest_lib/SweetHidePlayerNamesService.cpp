#include "SweetHidePlayerNamesService.h"
#include "MpActor.h"
#include "PartOne.h"

SweetHidePlayerNamesService::SweetHidePlayerNamesService(PartOne& partOne_)
  : partOne(partOne_)
{
  partOne.SetOnActorStreamIn([this](const MpActor& emitter,
                                    const MpObjectReference& listener,
                                    CreateActorMessage& message) {
    this->OnActorStreamIn(emitter, listener, message);
  });
}

void SweetHidePlayerNamesService::OnActorStreamIn(
  const MpActor& emitter, const MpObjectReference& listener,
  CreateActorMessage& message)
{
  if (!message.appearance.has_value()) {
    return;
  }
  // THORNSWOOD (Thornswood #7476): a person's name, or Stranger, as this
  // listener's game may be told it. See KnownNames.h.
  partOne.knownNames.Apply(emitter, listener, *message.appearance);
  if (!partOne.worldState.HasEspmFile("SweetPie.esp"))
    return;
  if (&emitter != &listener) {
    message.appearance->name = "Stranger";
  }
}
