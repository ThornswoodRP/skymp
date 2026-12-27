#include "OccupantBinding.h"

Napi::Value OccupantBinding::Get(Napi::Env env, ScampServer& scampServer,
                                 uint32_t formId)
{
  auto& partOne = scampServer.GetPartOne();
  auto& refr = partOne->worldState.GetFormAt<MpObjectReference>(formId);
  auto occupant = refr.GetOccupantHere();
  return Napi::Number::New(env, occupant ? occupant->GetFormId() : 0);
}
