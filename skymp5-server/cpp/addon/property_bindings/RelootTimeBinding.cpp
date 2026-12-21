#include "RelootTimeBinding.h"
#include "NapiHelper.h"
#include <chrono>
#include <cmath>
#include <stdexcept>

Napi::Value RelootTimeBinding::Get(Napi::Env env, ScampServer& scampServer,
                                   uint32_t formId)
{
  auto& partOne = scampServer.GetPartOne();

  auto& refr = partOne->worldState.GetFormAt<MpObjectReference>(formId);
  const auto seconds =
    std::chrono::duration<double>(refr.GetRelootTime()).count();
  return Napi::Number::New(env, seconds);
}

void RelootTimeBinding::Set(Napi::Env env, ScampServer& scampServer,
                            uint32_t formId, Napi::Value newValue)
{
  auto& partOne = scampServer.GetPartOne();

  const float seconds = NapiHelper::ExtractFloat(newValue, "relootTime");
  // A day at most, as a body's spawnDelay is held: a reference timed past
  // that is a mistake in the gamemode, not a rest.
  if (!std::isfinite(seconds) || seconds <= 0.f || seconds > 86400.f) {
    throw std::runtime_error(
      "relootTime is seconds, more than 0 and at most 86400");
  }

  auto& refr = partOne->worldState.GetFormAt<MpObjectReference>(formId);
  refr.SetRelootTime(
    std::chrono::duration_cast<std::chrono::system_clock::duration>(
      std::chrono::duration<double>(seconds)));
}
