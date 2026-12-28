#include "SpellHoldSecondsBinding.h"
#include "NapiHelper.h"
#include "gamemode_events/SpellHoldEvent.h"

SpellHoldEvent* SpellHoldSecondsBinding::FindEvent(ScampServer& scampServer,
                                                   uint32_t formId)
{
  auto& stack =
    scampServer.GetPartOne()->worldState.currentGameModeEventsStack;
  for (auto it = stack.rbegin(); it != stack.rend(); ++it) {
    auto hold = dynamic_cast<SpellHoldEvent*>(*it);
    if (hold && hold->GetTargetId() == formId) {
      return hold;
    }
  }
  return nullptr;
}

Napi::Value SpellHoldSecondsBinding::Get(Napi::Env env,
                                         ScampServer& scampServer,
                                         uint32_t formId)
{
  auto hold = FindEvent(scampServer, formId);
  return Napi::Number::New(env, hold ? hold->GetSeconds() : 0.f);
}

void SpellHoldSecondsBinding::Set(Napi::Env env, ScampServer& scampServer,
                                  uint32_t formId, Napi::Value newValue)
{
  auto hold = FindEvent(scampServer, formId);
  if (!hold) {
    spdlog::warn(
      "SpellHoldSecondsBinding::Set - {:x} is not inside its own onSpellHold "
      "event",
      formId);
    return;
  }
  const float seconds = NapiHelper::ExtractFloat(newValue, "spellHoldSeconds");
  if (!hold->SetSeconds(seconds)) {
    throw std::runtime_error("spellHoldSeconds must be 0 or more, got " +
                             std::to_string(seconds));
  }
}
