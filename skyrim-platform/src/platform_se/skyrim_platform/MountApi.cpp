#include "MountApi.h"
#include "NapiHelper.h"

namespace {
Napi::Value CurrentMount(const Napi::CallbackInfo& info)
{
  const auto id = NapiHelper::ExtractUInt32(info[0], "actorId");
  auto* actor = RE::TESForm::LookupByID<RE::Actor>(id);
  if (!actor) return info.Env().Null();
  RE::NiPointer<RE::Actor> horse;
  return actor->GetMount(horse) && horse
    ? Napi::Number::New(info.Env(), horse->GetFormID())
    : Napi::Number::New(info.Env(), 0);
}
}

void MountApi::Register(Napi::Env env, Napi::Object& exports)
{
  exports.Set("getCurrentMount", Napi::Function::New(env,
    NapiHelper::WrapCppExceptions(CurrentMount)));
}
