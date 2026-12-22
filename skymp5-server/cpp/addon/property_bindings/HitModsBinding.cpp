#include "HitModsBinding.h"
#include "HitMods.h"
#include "NapiHelper.h"

#include <string>

Napi::Value HitModsBinding::Get(Napi::Env env, ScampServer& scampServer,
                                uint32_t formId)
{
  auto& actor =
    scampServer.GetPartOne()->worldState.GetFormAt<MpActor>(formId);
  auto result = Napi::Object::New(env);
  for (const auto& [name, value] : actor.GetGamemodeHitMods()) {
    result.Set(name, Napi::Number::New(env, value));
  }
  return result;
}

void HitModsBinding::Set(Napi::Env env, ScampServer& scampServer,
                         uint32_t formId, Napi::Value newValue)
{
  auto& actor =
    scampServer.GetPartOne()->worldState.GetFormAt<MpActor>(formId);
  auto object = NapiHelper::ExtractObject(newValue, "hitMods");
  std::vector<std::pair<std::string, double>> named;
  const Napi::Array keys = object.GetPropertyNames();
  for (uint32_t i = 0; i < keys.Length(); ++i) {
    const std::string name = keys.Get(i).ToString().Utf8Value();
    named.emplace_back(
      name,
      NapiHelper::ExtractDouble(object.Get(name), ("hitMods." + name).data()));
  }
  actor.SetGamemodeHitMods(HitMods::FromNames(named));
}
