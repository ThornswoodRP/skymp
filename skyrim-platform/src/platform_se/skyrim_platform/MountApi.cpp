#include "MountApi.h"
#include "MountStorm.h"
#include "NapiHelper.h"

namespace {
MountStorm::Requests requests;
MountStorm::Effect<RE::ActorHandle> effect;

bool AdjustSpeed(RE::ActorHandle handle, float delta)
{
  const auto horse = handle.get();
  if (!horse) return false;
  horse->AsActorValueOwner()->RestoreActorValue(
    RE::ACTOR_VALUE_MODIFIER::kTemporary, RE::ActorValue::kSpeedMult, delta);
  return true;
}

void QueueStorm(uint32_t expected, float penalty)
{
  const bool storm = expected && penalty > 0.f && penalty < 100.f;
  auto* tasks = SKSE::GetTaskInterface();
  if (!tasks) return;
  if (const auto ticket = requests.Submit(storm)) {
    tasks->AddTask([ticket, expected, penalty, storm]() {
      if (!requests.Current(ticket)) return;
      RE::NiPointer<RE::Actor> horse;
      auto* player = RE::PlayerCharacter::GetSingleton();
      // The rider may already have left or taken another horse. Never look
      // up an arbitrary actor by the numeric form ID supplied by a script.
      if (storm && player && player->GetMount(horse) && horse) {
        effect.Update(horse->GetHandle(), horse->GetFormID(), expected, penalty,
          horse->AsActorValueOwner()->GetActorValue(RE::ActorValue::kSpeedMult),
          AdjustSpeed);
      } else {
        effect.Clear(AdjustSpeed);
      }
    });
  }
}

Napi::Value SetMountedStorm(const Napi::CallbackInfo& info)
{
  QueueStorm(NapiHelper::ExtractUInt32(info[0], "horseId"),
             NapiHelper::ExtractFloat(info[1], "penalty"));
  return info.Env().Undefined();
}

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

void MountApi::ClientClosed()
{
  // Explicit destruction sends no disconnect packet to the client.
  QueueStorm(0, 0.f);
}

void MountApi::BeforeLoad()
{
  requests.Invalidate();
  effect.Clear(AdjustSpeed);
}

void MountApi::ForgetStorm()
{
  requests.Invalidate();
  effect.Forget();
}

void MountApi::Register(Napi::Env env, Napi::Object& exports)
{
  exports.Set("getCurrentMount", Napi::Function::New(env,
    NapiHelper::WrapCppExceptions(CurrentMount)));
  exports.Set("setMountedStorm", Napi::Function::New(env,
    NapiHelper::WrapCppExceptions(SetMountedStorm)));
}
