#include "LockHeldByGamemodeBinding.h"
#include "NapiHelper.h"

Napi::Value LockHeldByGamemodeBinding::Get(Napi::Env env,
                                           ScampServer& scampServer,
                                           uint32_t formId)
{
  auto& partOne = scampServer.GetPartOne();

  auto& refr = partOne->worldState.GetFormAt<MpObjectReference>(formId);
  return Napi::Boolean::New(env, refr.IsLockHeldByGamemode());
}

void LockHeldByGamemodeBinding::Set(Napi::Env env, ScampServer& scampServer,
                                    uint32_t formId, Napi::Value newValue)
{
  auto& partOne = scampServer.GetPartOne();

  auto& refr = partOne->worldState.GetFormAt<MpObjectReference>(formId);
  refr.SetLockHeldByGamemode(NapiHelper::ExtractBoolean(newValue, "newValue"));
}
