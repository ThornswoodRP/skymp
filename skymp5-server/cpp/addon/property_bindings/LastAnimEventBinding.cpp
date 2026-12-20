#include "LastAnimEventBinding.h"

Napi::Value LastAnimEventBinding::Get(Napi::Env env, ScampServer& scampServer,
                                      uint32_t formId)
{
  auto& partOne = scampServer.GetPartOne();

  auto& refr = partOne->worldState.GetFormAt<MpObjectReference>(formId);

  if (auto actor = refr.AsActor()) {
    auto animData = actor->GetLastAnimEvent();
    if (animData.has_value()) {
      return Napi::String::New(env, animData->animEventName);
    }
    return env.Null();
  }

  /*
    THORNSWOOD PATCH (Thornswood #9536). Any other reference gives the
    animation the server last played on it (PlayAnimation and
    PlayAnimationAndWait), the one every client that streams it in is shown:
    a gate's "open" or "close". The server's NPC routes read it to know
    whether a gate stands shut. Until now this was undefined for anything
    that is not an actor, so nothing on the server could tell.
  */
  const auto& lastAnimation = refr.GetLastAnimation();
  if (lastAnimation.has_value()) {
    return Napi::String::New(env, *lastAnimation);
  }
  return env.Null();
}
