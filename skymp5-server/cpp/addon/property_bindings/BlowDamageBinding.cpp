#include "BlowDamageBinding.h"
#include "NapiHelper.h"
#include "gamemode_events/BlowEvent.h"

BlowEvent* BlowDamageBinding::FindBlowEvent(ScampServer& scampServer,
                                            uint32_t formId)
{
  auto& stack =
    scampServer.GetPartOne()->worldState.currentGameModeEventsStack;
  for (auto it = stack.rbegin(); it != stack.rend(); ++it) {
    auto blow = dynamic_cast<BlowEvent*>(*it);
    if (blow && blow->GetTargetId() == formId) {
      return blow;
    }
  }
  return nullptr;
}

Napi::Value BlowDamageBinding::Get(Napi::Env env, ScampServer& scampServer,
                                   uint32_t formId)
{
  auto blow = FindBlowEvent(scampServer, formId);
  return Napi::Number::New(env, blow ? blow->GetDamage() : 0.f);
}

void BlowDamageBinding::Set(Napi::Env env, ScampServer& scampServer,
                            uint32_t formId, Napi::Value newValue)
{
  auto blow = FindBlowEvent(scampServer, formId);
  if (!blow) {
    spdlog::warn("BlowDamageBinding::Set - {:x} is not inside its own onBlow "
                 "event",
                 formId);
    return;
  }
  const float damage = NapiHelper::ExtractFloat(newValue, "blowDamage");
  if (!blow->SetDamage(damage)) {
    throw std::runtime_error("blowDamage must be 0 or more, got " +
                             std::to_string(damage));
  }
}
