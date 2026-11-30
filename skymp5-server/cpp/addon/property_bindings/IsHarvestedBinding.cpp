#include "IsHarvestedBinding.h"

/*
  THORNSWOOD PATCH (Thornswood #7472). The gamemode answers every press on a
  crop itself (mp.onActivate returns false), so ProcessActivateNormal never
  runs and nothing set a crop's harvested flag: the server held every plot
  unpicked, and each client put that back on the plot whenever it streamed
  in, whatever the plot held. This lets the gamemode say whether a plot is
  picked. SetHarvested keeps it on the change form, so it outlasts a
  restart, and sends it to everyone the reference is streamed to.
*/
Napi::Value IsHarvestedBinding::Get(Napi::Env env, ScampServer& scampServer,
                                    uint32_t formId)
{
  auto& partOne = scampServer.GetPartOne();

  auto& refr = partOne->worldState.GetFormAt<MpObjectReference>(formId);
  return Napi::Boolean::New(env, refr.IsHarvested());
}

void IsHarvestedBinding::Set(Napi::Env env, ScampServer& scampServer,
                             uint32_t formId, Napi::Value newValue)
{
  auto& partOne = scampServer.GetPartOne();

  auto& refr = partOne->worldState.GetFormAt<MpObjectReference>(formId);
  refr.SetHarvested(newValue.As<Napi::Boolean>().Value());
}
