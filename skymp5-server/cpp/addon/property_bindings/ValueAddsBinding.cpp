#include "ValueAddsBinding.h"
#include "ActorCombatValues.h"
#include "NapiHelper.h"

#include <string>

Napi::Value ValueAddsBinding::Get(Napi::Env env, ScampServer& scampServer,
                                  uint32_t formId)
{
  auto& actor =
    scampServer.GetPartOne()->worldState.GetFormAt<MpActor>(formId);
  auto result = Napi::Object::New(env);
  for (const auto& [av, add] : actor.GetGamemodeValueAdds()) {
    result.Set(std::string(ActorCombatValues::NameOf(av)),
               Napi::Number::New(env, add));
  }
  return result;
}

void ValueAddsBinding::Set(Napi::Env env, ScampServer& scampServer,
                           uint32_t formId, Napi::Value newValue)
{
  auto& actor =
    scampServer.GetPartOne()->worldState.GetFormAt<MpActor>(formId);
  auto object = NapiHelper::ExtractObject(newValue, "valueAdds");
  std::vector<std::pair<std::string, double>> named;
  const Napi::Array keys = object.GetPropertyNames();
  for (uint32_t i = 0; i < keys.Length(); ++i) {
    const std::string name = keys.Get(i).ToString().Utf8Value();
    named.emplace_back(name,
                       NapiHelper::ExtractDouble(
                         object.Get(name), ("valueAdds." + name).data()));
  }
  actor.SetGamemodeValueAdds(ActorCombatValues::AddsFromNames(named));
}
