#include "LockLatchBinding.h"
#include "NapiHelper.h"

Napi::Value LockLatchBinding::Get(Napi::Env env, ScampServer& scampServer,
                                  uint32_t formId)
{
  auto& partOne = scampServer.GetPartOne();

  auto& refr = partOne->worldState.GetFormAt<MpObjectReference>(formId);
  return Napi::Boolean::New(env, refr.HasLockLatch());
}

void LockLatchBinding::Set(Napi::Env env, ScampServer& scampServer,
                           uint32_t formId, Napi::Value newValue)
{
  auto& partOne = scampServer.GetPartOne();

  auto& refr = partOne->worldState.GetFormAt<MpObjectReference>(formId);
  refr.SetLockLatch(NapiHelper::ExtractBoolean(newValue, "newValue"));
}
